/*
 * fwupdmgr — the firmware of the chips beside the main one (ADR 076), under the name of
 * fwupd's own client.
 *
 *   fwupdmgr get-devices              one line per companion: running and pinned version,
 *                                     the catalogue image on this device, recovery, verdict
 *   fwupdmgr get-updates              list, publish it as /run/companions, and say whether the
 *                                     last update took (the one-shot of init.yaml)
 *   fwupdmgr update [ID] [--dry-run] [--yes] [--force --reason "<why>"]
 *                                     with no ID, the first companion
 *
 * The kernel's /dev/companion<N> is the transport and the facts; every decision is fwupd_core.c
 * (host-tested). Exit status: 0 done, 1 failed, 2 usage, 10 and up one per refusal
 * (fwupd_core.h), so a person and the PC side (`dbt companion`) tell them apart.
 */

#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include <duneos/bin_args.h>
#include <duneos/companion.h>
#include <duneos/ambient.h>
#include <duneos/battery_ioctl.h>

#include "fwupd_core.h"
#include "sha256.h"

extern void duneos_exit(int code);
extern void esp_restart(void);
extern int usleep(unsigned int usec);
extern int duneos_supervisor_stop_by_name(const char *name);

#define COMPANION_NODES  4
#define CATALOGUE_MAX    4096
#define LOG_PATH         "/sd/var/log/fwupd.log"
#define PENDING_PATH     "/fwupd.pending"
#define PUBLISH_PATH     "/run/companions"
#define RESTART_WAIT_S   6

static const char *const FIRMWARE_DIRS[] = { "/lib/firmware", "/sd/lib/firmware" };
#define N_DIRS (sizeof(FIRMWARE_DIRS) / sizeof(FIRMWARE_DIRS[0]))

static char s_catalogue[CATALOGUE_MAX];
static uint8_t s_chunk[COMPANION_CHUNK_MAX];

static void say(const char *s) { write(STDOUT_FILENO, s, strlen(s)); }

static void sayf(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static void sayf(const char *fmt, ...)
{
    char b[256];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(b, sizeof(b), fmt, ap);
    va_end(ap);
    say(b);
}

static void fail_msg(const char *msg)
{
    char b[320];
    int n = snprintf(b, sizeof(b), "fwupdmgr: %s\r\n", msg);
    if (n > 0)
        write(STDERR_FILENO, b, (size_t)(n >= (int)sizeof(b) ? (int)sizeof(b) - 1 : n));
}

static void errf(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static void errf(const char *fmt, ...)
{
    char b[256];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(b, sizeof(b), fmt, ap);
    va_end(ap);
    write(STDERR_FILENO, b, strlen(b));
}

/* ---- the companions --------------------------------------------------------------------- */

static int open_node(int n, int flags)
{
    char path[24];
    snprintf(path, sizeof(path), "/dev/companion%d", n);
    return open(path, flags);
}

static int find_companion(const char *id, int flags, companion_info_t *info)
{
    for (int n = 0; n < COMPANION_NODES; n++) {
        int fd = open_node(n, flags);
        if (fd < 0)
            continue;
        if (ioctl(fd, COMPANION_GET_INFO, info) == 0 && (!id || strcmp(info->id, id) == 0))
            return fd;
        close(fd);
    }
    return -1;
}

static void note(int fd, const char *text)
{
    char buf[COMPANION_NOTE_MAX];
    snprintf(buf, sizeof(buf), "%s", text);
    ioctl(fd, COMPANION_NOTE, buf);
}

/* ---- the catalogue and the image on this device ----------------------------------------- */

typedef enum { IMG_ABSENT, IMG_HASH_BAD, IMG_PRESENT } img_state_t;

static const char *img_state_name(img_state_t s)
{
    return s == IMG_PRESENT ? "present" : s == IMG_HASH_BAD ? "hash-bad" : "absent";
}

typedef struct {
    fwupd_entry_t     entry;
    bool              have_entry;
    char              path[64];
    img_state_t       state;
    uint32_t          size;
    char              sha[SHA256_HEX_LEN + 1];
    fwupd_image_hdr_t hdr;
    bool              hdr_ok;
} resolved_t;

static ssize_t read_whole(const char *path, char *buf, size_t cap)
{
    int fd = open(path, O_RDONLY);
    if (fd < 0)
        return -1;
    size_t have = 0;
    for (;;) {
        ssize_t n = read(fd, buf + have, cap - 1 - have);
        if (n <= 0)
            break;
        have += (size_t)n;
        if (have >= cap - 1)
            break;
    }
    close(fd);
    buf[have] = '\0';
    return (ssize_t)have;
}

/* Size, sha256 and header of the file, read once. */
static int inspect(resolved_t *r)
{
    int fd = open(r->path, O_RDONLY);
    if (fd < 0)
        return -1;
    sha256_t sha;
    sha256_init(&sha);
    uint32_t total = 0;
    bool first = true;
    r->hdr_ok = false;
    for (;;) {
        ssize_t n = read(fd, s_chunk, sizeof(s_chunk));
        if (n < 0) {
            close(fd);
            return -1;
        }
        if (n == 0)
            break;
        if (first) {
            first = false;
            r->hdr_ok = (size_t)n >= FWUPD_HEADER_BYTES &&
                        fwupd_parse_image_header(s_chunk, (size_t)n, &r->hdr) == 0;
        }
        sha256_update(&sha, s_chunk, (size_t)n);
        total += (uint32_t)n;
    }
    close(fd);
    r->size = total;
    sha256_final_hex(&sha, r->sha);
    return 0;
}

/* The catalogue entry of the companion's image and the file it names, flash first, then the
 * card. An entry with no file anywhere is "absent", a file that is not the catalogue's
 * "hash-bad". */
static void resolve(const companion_info_t *info, resolved_t *r)
{
    memset(r, 0, sizeof(*r));
    r->state = IMG_ABSENT;
    for (size_t i = 0; i < N_DIRS; i++) {
        char cat[48];
        snprintf(cat, sizeof(cat), "%s/catalogue.json", FIRMWARE_DIRS[i]);
        ssize_t len = read_whole(cat, s_catalogue, sizeof(s_catalogue));
        fwupd_entry_t e;
        if (len <= 0 || fwupd_catalogue_find(s_catalogue, (size_t)len, info->image, &e) != 0)
            continue;
        if (!r->have_entry) {
            r->entry = e;
            r->have_entry = true;
        }
        char path[64];
        snprintf(path, sizeof(path), "%s/%s-%s.bin", FIRMWARE_DIRS[i], e.id, e.version);
        struct stat st;
        if (stat(path, &st) != 0)
            continue;
        r->entry = e;
        snprintf(r->path, sizeof(r->path), "%s", path);
        if (inspect(r) != 0)
            continue;
        r->state = (r->hdr_ok && r->size == e.size && strcmp(r->sha, e.sha256) == 0)
                       ? IMG_PRESENT : IMG_HASH_BAD;
        return;
    }
}

/* ---- list and check ---------------------------------------------------------------------- */

static int render_line(const companion_info_t *info, const resolved_t *r, char *out, size_t cap)
{
    return snprintf(out, cap, "%s chip=%s running=%s pinned=%s image=%s recovery=%s verdict=%s\n",
                    info->id, info->chip, info->running_valid ? info->running : "unreadable",
                    info->pinned, img_state_name(r->state), fwupd_recovery_name(info->recovery),
                    companion_verdict_name(info->verdict));
}

static void print_lines(const char *text)
{
    for (const char *p = text; *p; p++) {
        if (*p == '\n')
            write(STDOUT_FILENO, "\r\n", 2);
        else
            write(STDOUT_FILENO, p, 1);
    }
}

static void publish(const char *text)
{
    int fd = open(PUBLISH_PATH, O_WRONLY | O_CREAT | O_TRUNC);
    if (fd < 0)
        return;
    write(fd, text, strlen(text));
    close(fd);
}

/* The pending marker of an update: "<id> <from> <target>". Compared with what runs now. */
static void report_last_update(const companion_info_t *info, int fd)
{
    char line[96];
    ssize_t n = read_whole(PENDING_PATH, line, sizeof(line));
    if (n <= 0)
        return;
    /* "<id> <from> <target>\n" */
    char *id = line, *from = strchr(line, ' ');
    if (!from)
        return;
    *from++ = '\0';
    char *target = strchr(from, ' ');
    if (!target)
        return;
    *target++ = '\0';
    char *eol = strchr(target, '\n');
    if (eol)
        *eol = '\0';
    if (strcmp(id, info->id) != 0)
        return;
    char msg[COMPANION_NOTE_MAX];
    if (info->running_valid && strcmp(info->running, target) == 0) {
        snprintf(msg, sizeof(msg), "fwupdmgr: %s updated %s -> %s", id, from, info->running);
        note(fd, msg);
        say(msg);
        say("\r\n");
    } else {
        snprintf(msg, sizeof(msg), "fwupdmgr: %s update NOT effective (running %s, wanted %s)",
                 id, info->running_valid ? info->running : "unreadable", target);
        note(fd, msg);
        errf("%s\r\n", msg);
    }
    unlink(PENDING_PATH);
}

static int cmd_list(bool is_check)
{
    char all[512];
    size_t used = 0;
    int found = 0;

    all[0] = '\0';
    for (int n = 0; n < COMPANION_NODES; n++) {
        int fd = open_node(n, O_RDONLY);
        if (fd < 0)
            continue;
        companion_info_t info;
        if (ioctl(fd, COMPANION_GET_INFO, &info) != 0) {
            errf("fwupdmgr: companion%d does not answer (%s)\r\n", n,
                 errno == ETIMEDOUT ? "timed out" : "error");
            close(fd);
            continue;
        }
        found++;
        resolved_t r;
        resolve(&info, &r);
        char line[160];
        int len = render_line(&info, &r, line, sizeof(line));
        if (len > 0 && used + (size_t)len < sizeof(all)) {
            memcpy(all + used, line, (size_t)len + 1);
            used += (size_t)len;
        }
        if (is_check)
            report_last_update(&info, fd);
        close(fd);
    }
    if (!found) {
        fail_msg("no companion on this board");
        return FWUPD_REFUSE_NO_COMPANION;
    }
    print_lines(all);
    if (is_check)
        publish(all);
    return FWUPD_OK;
}

/* ---- apply --------------------------------------------------------------------------------- */

typedef struct {
    int  dev, img;
} stream_ctx_t;

static ssize_t io_read(void *c, void *buf, size_t len) { return read(((stream_ctx_t *)c)->img, buf, len); }
static int io_begin(void *c, uint32_t size)
{
    return ioctl(((stream_ctx_t *)c)->dev, COMPANION_UPDATE_BEGIN, &size);
}
static ssize_t io_write(void *c, const void *buf, size_t len)
{
    return write(((stream_ctx_t *)c)->dev, buf, len);
}
static int io_end(void *c)      { return ioctl(((stream_ctx_t *)c)->dev, COMPANION_UPDATE_END, 0); }
static int io_activate(void *c) { return ioctl(((stream_ctx_t *)c)->dev, COMPANION_UPDATE_ACTIVATE, 0); }
static int io_abort(void *c)    { return ioctl(((stream_ctx_t *)c)->dev, COMPANION_UPDATE_ABORT, 0); }

static const fwupd_io_t IO = {
    .read_image = io_read, .begin = io_begin, .write = io_write,
    .end = io_end, .activate = io_activate, .abort = io_abort,
};

static void battery_state(bool *declared, int *percent)
{
    char text[256];
    *declared = false;
    *percent = -1;
    ssize_t n = read_whole("/board.info", text, sizeof(text));
    if (n <= 0 || !strstr(text, "battery: true"))
        return;
    *declared = true;
    battery_info_t b;
    if (battery_sys_read(&b) == 0)
        *percent = b.percent;
}

static bool typed_yes(void)
{
    char line[16];
    say("type yes to update: ");
    ssize_t n = read(STDIN_FILENO, line, sizeof(line) - 1);
    if (n <= 0)
        return false;
    line[n] = '\0';
    char *end = line + strlen(line);
    while (end > line && (end[-1] == '\n' || end[-1] == '\r' || end[-1] == ' '))
        *--end = '\0';
    return strcmp(line, "yes") == 0;
}

static void record_forced(int dev, const companion_info_t *info, const char *reason)
{
    char msg[COMPANION_NOTE_MAX];
    snprintf(msg, sizeof(msg), "fwupdmgr: forced apply of %s, %s -> %s: %s", info->id,
             info->running_valid ? info->running : "unreadable", info->pinned, reason);
    note(dev, msg);

    mkdir("/sd/var", 0777);
    mkdir("/sd/var/log", 0777);
    int fd = open(LOG_PATH, O_WRONLY | O_CREAT | O_APPEND);
    if (fd < 0)
        return;
    char line[COMPANION_NOTE_MAX + 24];
    int n = snprintf(line, sizeof(line), "t=%ld %s\n", (long)time(NULL), msg);
    if (n > 0)
        write(fd, line, (size_t)(n >= (int)sizeof(line) ? (int)sizeof(line) - 1 : n));
    close(fd);
}

typedef struct {
    const char *id;
    bool        dry_run, yes, force;
    const char *reason;
} apply_args_t;

static int parse_apply(int argc, char **argv, apply_args_t *a)
{
    memset(a, 0, sizeof(*a));
    for (int i = 2; i < argc; i++) {
        if (strcmp(argv[i], "--dry-run") == 0) a->dry_run = true;
        else if (strcmp(argv[i], "--yes") == 0) a->yes = true;
        else if (strcmp(argv[i], "--force") == 0) a->force = true;
        else if (strcmp(argv[i], "--reason") == 0 && i + 1 < argc) a->reason = argv[++i];
        else if (strncmp(argv[i], "--reason=", 9) == 0) a->reason = argv[i] + 9;
        else if (argv[i][0] != '-' && !a->id) a->id = argv[i];
        else return -1;
    }
    if (a->reason && strlen(a->reason) >= FWUPD_REASON_MAX)
        return -1;
    return 0;
}

static int cmd_apply(const apply_args_t *a)
{
    companion_info_t info;
    int dev = find_companion(a->id, O_RDONLY, &info);
    if (dev < 0) {
        errf("fwupdmgr: no companion '%s' on this board\r\n", a->id ? a->id : "");
        return FWUPD_REFUSE_NO_COMPANION;
    }

    resolved_t r;
    resolve(&info, &r);
    char msg[320];
    if (!r.have_entry) {
        fail_msg("no firmware catalogue on this device (/lib/firmware/catalogue.json): stage "
                 "it with `dbt system deploy` or `dbt system flash`");
        close(dev);
        return FWUPD_REFUSE_NO_CATALOGUE;
    }
    if (r.state == IMG_ABSENT) {
        errf("fwupdmgr: the image %s %s is not on this device: stage it with `dbt system deploy` "
             "or `dbt system flash`\r\n", r.entry.id, r.entry.version);
        close(dev);
        return FWUPD_REFUSE_NO_IMAGE;
    }

    fwupd_plan_t plan = {
        .info = &info, .entry = &r.entry,
        .image_chip_id = r.hdr_ok ? r.hdr.chip_id : 0xFFFE,
        .image_version = r.hdr_ok ? r.hdr.version : "",
        .image_size = r.size, .image_sha256 = r.sha,
        .force = a->force, .reason = a->reason,
    };
    battery_state(&plan.battery_declared, &plan.battery_percent);

    int rc = fwupd_check(&plan, msg, sizeof(msg));
    if (rc != FWUPD_OK) {
        fail_msg(msg);
        close(dev);
        return rc;
    }

    char text[384];
    fwupd_describe(&plan, text, sizeof(text));
    say(text);
    if (a->dry_run) {
        say("dry run: nothing was sent to the companion\r\n");
        close(dev);
        return FWUPD_OK;
    }

    rc = fwupd_confirm(a->yes, a->yes ? false : typed_yes(), msg, sizeof(msg));
    if (rc != FWUPD_OK) {
        fail_msg(msg);
        close(dev);
        return rc;
    }

    close(dev);
    dev = find_companion(a->id, O_RDWR, &info);
    if (dev < 0) {
        fail_msg("the companion is busy: another update is running");
        return FWUPD_FAILED;
    }
    if (a->force)
        record_forced(dev, &info, a->reason);
    else {
        char start[COMPANION_NOTE_MAX];
        snprintf(start, sizeof(start), "fwupdmgr: apply %s, %s -> %s", info.id,
                 info.running_valid ? info.running : "unreadable", info.pinned);
        note(dev, start);
    }

    /* The radio is the companion's job and an update is traffic on the same link: stop the
     * daemon that owns it. The reboot below brings it back. */
    duneos_supervisor_stop_by_name("wpa_supplicant");

    stream_ctx_t ctx = { .dev = dev, .img = open(r.path, O_RDONLY) };
    if (ctx.img < 0) {
        fail_msg("the image cannot be opened");
        close(dev);
        return FWUPD_FAILED;
    }
    say("updating, do not remove power...\r\n");
    rc = fwupd_stream(&IO, &ctx, r.size, r.entry.sha256, msg, sizeof(msg));
    close(ctx.img);
    if (rc != FWUPD_OK) {
        fail_msg(msg);
        close(dev);
        return rc;
    }

    int pending = open(PENDING_PATH, O_WRONLY | O_CREAT | O_TRUNC);
    if (pending >= 0) {
        char line[96];
        int n = snprintf(line, sizeof(line), "%s %s %s\n", info.id,
                         info.running_valid ? info.running : "unreadable", info.pinned);
        if (n > 0)
            write(pending, line, (size_t)n);
        close(pending);
    }
    close(dev);
    sayf("fwupdmgr: %s written; restarting the board to resynchronise\r\n", info.id);
    for (int s = 0; s < RESTART_WAIT_S; s++)
        usleep(1000000);
    esp_restart();
    return FWUPD_OK;
}

#define USAGE "usage: fwupdmgr get-devices | get-updates | update [ID] [--dry-run] [--yes] [--force --reason \"<why>\"]\r\n"

void app_main(void)
{
    char ab[DUNEOS_EXEC_ARGS_BUF_SIZE];
    char *argv[10]; char *cwd;
    int argc = duneos_bin_args(ab, sizeof(ab), &cwd, argv, 10);
    int rc;

    if (argc > 1 && argv[1][0] == '-' && argv[1][1]) {
        duneos_bin_badopt("fwupdmgr", argv[1][1], USAGE);
        duneos_exit(FWUPD_USAGE);
    }

    /* argc 0: started by init.yaml, with no command line: the boot-time check. */
    if (argc == 0) {
        rc = cmd_list(true);
    } else if (argc == 2 && strcmp(argv[1], "get-devices") == 0) {
        rc = cmd_list(false);
    } else if (argc == 2 && strcmp(argv[1], "get-updates") == 0) {
        rc = cmd_list(true);
    } else if (argc >= 2 && strcmp(argv[1], "update") == 0) {
        apply_args_t a;
        if (parse_apply(argc, argv, &a) != 0) {
            write(STDERR_FILENO, USAGE, strlen(USAGE));
            rc = FWUPD_USAGE;
        } else {
            rc = cmd_apply(&a);
        }
    } else {
        write(STDERR_FILENO, USAGE, strlen(USAGE));
        rc = FWUPD_USAGE;
    }
    if (rc != FWUPD_OK)
        duneos_exit(rc);
}
