/*
 * service — the front end of sysvinit: `service NAME start|stop|restart|status` and
 * `service --status-all`. A service is an app the supervisor runs or keeps stopped, or one
 * listed in init.yaml. Exit statuses are the LSB's: `status` gives 0 running, 3 stopped; to
 * start what runs and to stop what is stopped is a success.
 */
#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include <duneos/bin_args.h>
#include <duneos/libdune.h>

extern int duneos_supervisor_stop_by_name(const char *name);
extern int duneos_supervisor_start_by_name(const char *name);
extern int usleep(unsigned int usec);

#define MAX_ROWS       16      /* the kernel's list has no bound; running services come first in it */
#define MAX_INIT       16      /* names of init.yaml remembered, so one in both files prints once */
#define EXIT_BAD_ARG   2
#define EXIT_STOPPED   3
/* An app ends within 1 s, or 15 s when it is held up in the radio (DUNEOS_STOP_DEFER_MAX_MS). */
#define STOP_POLL_US   50000u
#define STOP_POLLS     320

#ifndef SERVICE_INIT_FLASH
#define SERVICE_INIT_FLASH "/init.yaml"
#define SERVICE_INIT_SD    "/sd/init.yaml"
#endif

#define USAGE "usage: service NAME start|stop|restart|status | service --status-all"

static duneos_slot_info_t s_rows[MAX_ROWS + MAX_INIT];
static int                s_nrows;

__attribute__((format(printf, 1, 2))) static void outf(const char *fmt, ...)
{
    char    buf[160];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    if (n >= (int)sizeof(buf)) n = (int)sizeof(buf) - 1;
    if (n > 0) write(STDOUT_FILENO, buf, (size_t)n);
}

__attribute__((noreturn, format(printf, 2, 3))) static void die(int status, const char *fmt, ...)
{
    char    m[128];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(m, sizeof(m), fmt, ap);
    va_end(ap);
    duneos_bin_err("service", m);
    duneos_exit(status);
    __builtin_unreachable();
}

static void load_rows(void)
{
    s_nrows = duneos_supervisor_list_slots(s_rows, MAX_ROWS);
    if (s_nrows < 0) die(1, "cannot list the services");
}

static const duneos_slot_info_t *find_row(const char *name)
{
    for (int i = 0; i < s_nrows; i++)
        if (strcmp(s_rows[i].name, name) == 0) return &s_rows[i];
    return NULL;
}

static int running(const char *name)
{
    int n = 0;
    load_rows();
    for (int i = 0; i < s_nrows; i++) n += s_rows[i].active && strcmp(s_rows[i].name, name) == 0;
    return n;
}

/* --- init.yaml, read as the kernel's init.c does: only the `path:` keys matter here --- */

typedef struct {
    const char *name;        /* the service looked for, or NULL to print the stopped ones */
    char       *path;        /* where its path goes, when not NULL */
    size_t      n;
} init_ctx_t;

static bool init_entry(char *line, const init_ctx_t *c)
{
    char *p = line + strspn(line, " \t");
    if (*p == '-') p += 1 + strspn(p + 1, " \t");
    if (strncmp(p, "path:", 5) != 0) return false;
    p += 5 + strspn(p + 5, " \t");
    p[strcspn(p, " \t\r")] = '\0';

    const char *base = strrchr(p, '/');
    base = base ? base + 1 : p;
    size_t len = strlen(base);
    if (len > 4 && strcmp(base + len - 4, ".dap") == 0) len -= 4;
    if (len == 0) return false;

    if (c->name) {
        if (strlen(c->name) != len || memcmp(c->name, base, len) != 0) return false;
        if (c->path) snprintf(c->path, c->n, "%s%s", p[0] == '/' ? "" : "/", p);
        return true;
    }
    duneos_slot_info_t row = { .active = false };
    snprintf(row.name, sizeof(row.name), "%.*s", (int)len, base);
    if (find_row(row.name)) return false;
    outf(" [ - ]  %s\r\n", row.name);
    if (s_nrows < MAX_ROWS + MAX_INIT) s_rows[s_nrows++] = row;
    return false;
}

static bool init_file(const char *file, const init_ctx_t *c)
{
    int fd = open(file, O_RDONLY);
    if (fd < 0) return false;
    char    chunk[64], line[256];
    size_t  len = 0;
    bool    hit = false;
    ssize_t got;
    while (!hit && (got = read(fd, chunk, sizeof(chunk))) > 0) {
        for (ssize_t i = 0; i < got && !hit; i++) {
            if (chunk[i] != '\n') {
                if (len < sizeof(line) - 1) line[len++] = chunk[i];
                continue;
            }
            line[len] = '\0';
            len = 0;
            hit = init_entry(line, c);
        }
    }
    close(fd);
    line[len] = '\0';
    return hit || init_entry(line, c);
}

/* The flash's entry wins over the card's, as at boot. */
static bool init_find(const char *name, char *path, size_t n)
{
    const init_ctx_t c = { .name = name, .path = path, .n = n };
    return init_file(SERVICE_INIT_FLASH, &c) || init_file(SERVICE_INIT_SD, &c);
}

/* --- the actions --- */

static void status_all(void)
{
    load_rows();
    for (int i = 0; i < s_nrows; i++) outf(" [ %c ]  %s\r\n", s_rows[i].active ? '+' : '-', s_rows[i].name);
    init_file(SERVICE_INIT_FLASH, &(init_ctx_t){ 0 });
    init_file(SERVICE_INIT_SD, &(init_ctx_t){ 0 });
}

static void need_known(const char *name)
{
    if (!find_row(name) && !init_find(name, NULL, 0)) die(1, "%s: unrecognized service", name);
}

static void status(const char *name)
{
    static const char *const policy[] = { "no", "always", "on-failure" };
    load_rows();
    need_known(name);
    const duneos_slot_info_t *r = find_row(name);
    if (!r || !r->active) {
        outf("%s is stopped\r\n", name);
        duneos_exit(EXIT_STOPPED);
    }
    outf("%s is running (restart: %s, restarts: %u)\r\n", name,
         r->restart_policy >= 0 && r->restart_policy < 3 ? policy[r->restart_policy] : "?",
         (unsigned)r->restart_count);
}

static void start(const char *name)
{
    char path[256];
    int  rc = duneos_supervisor_start_by_name(name);
    if (rc == -ENOENT) {
        if (!init_find(name, path, sizeof(path))) die(1, "%s: unrecognized service", name);
        rc = duneos_supervisor_launch(path);
    }
    if (rc == -EALREADY) outf("%s is already running\r\n", name);
    else if (rc == 0) outf("%s started\r\n", name);
    else if (rc == -ENOMEM) die(1, "%s: out of memory", name);
    else die(1, "%s: failed to start (%d)", name, rc);
}

static void stop(const char *name)
{
    int before = running(name);
    int rc     = duneos_supervisor_stop_by_name(name);
    switch (rc) {
    case 0: break;
    case -ENOENT:
        need_known(name);
        outf("%s is not running\r\n", name);
        return;
    case -EBUSY:  die(1, "%s is this shell", name);
    case -EAGAIN: die(1, "%s is still starting, try again", name);
    default:      die(1, "%s: failed to stop (%d)", name, rc);
    }
    /* The kernel only queued it: a `start` typed next would find the old one still running. */
    for (int i = 0; before > 0 && running(name) >= before; i++) {
        if (i == STOP_POLLS) die(1, "%s has not stopped yet", name);
        usleep(STOP_POLL_US);
    }
    outf("%s stopped\r\n", name);
}

static void restart(const char *name)
{
    int rc = duneos_supervisor_restart_by_name(name);
    switch (rc) {
    case 0:       outf("%s restarting\r\n", name); return;
    case -ENOENT: start(name); return;
    case -EBUSY:  die(1, "%s was started from a shell: stop it and type its command again", name);
    case -EAGAIN: die(1, "%s is still starting, try again", name);
    default:      die(1, "%s: failed to restart (%d)", name, rc);
    }
}

void app_main(void)
{
    char  buf[DUNEOS_EXEC_ARGS_BUF_SIZE];
    char *argv[5];
    char *cwd;
    int   argc = duneos_bin_args(buf, sizeof(buf), &cwd, argv, 5);
    if (argc == 0) die(1, "no arguments received \xe2\x80\x94 command not run");

    const bool all = argc > 1 && strcmp(argv[1], "--status-all") == 0;
    for (int i = 1 + all; i < argc; i++)
        if (argv[i][0] == '-') die(1, "%s is not supported", argv[i]);
    if (argc != (all ? 2 : 3)) die(1, "%s", USAGE);
    if (all) {
        status_all();
        return;
    }
    const char *name = argv[1], *action = argv[2];
    if (strcmp(action, "start") == 0) start(name);
    else if (strcmp(action, "stop") == 0) stop(name);
    else if (strcmp(action, "restart") == 0) restart(name);
    else if (strcmp(action, "status") == 0) status(name);
    else die(EXIT_BAD_ARG, "%s: %s is not supported, use start, stop, restart or status", name, action);
}
