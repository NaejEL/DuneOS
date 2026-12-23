/*
 * syslogd — the system logger, BusyBox syslogd's name and flags (ADR 038, ADR 083).
 *
 * Drains the kernel log (/dev/kmsg) into /var/log files by the rules of /etc/syslog.conf
 * (override: /data/syslogd/syslog.conf) and keeps every log under the root bounded:
 * a file that reaches -s KiB rotates to <file>.0 ... <file>.(N-1), N = -b, and the oldest
 * rotated files go first when the directory passes its cap. The apps' own files
 * (<app>.log, written by dlog) rotate the same way.
 *
 * Logs live on the card (/sd/var/log) or nowhere: without one the daemon idles, because a
 * log line on the internal flash costs an erase. The log root, the line format and the
 * rotation are in syslogd_cli.c and sdk/log/logfmt.c, which the host suite tests.
 *
 * No /dev/log: DuneOS has no AF_UNIX datagram socket, so apps keep writing through dlog,
 * which emits the same line format.
 */

#include <unistd.h>
#include <fcntl.h>
#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#include <dirent.h>
#include <sys/stat.h>

#include <duneos/bin_args.h>
#include <duneos/libdune.h>
#include <duneos/logfmt.h>

#include "syslogd_cli.h"

extern int usleep(unsigned int useconds);

#define INTERVAL_S    30
#define MAX_ENTRIES   24
#define NAME_LEN      48
#define CONF_BUF_SIZE 512

static syslogd_args_t s_args;
static syslogd_conf_t s_conf;
static char s_host[LOG_NAME_MAX];
static char s_names[MAX_ENTRIES][NAME_LEN];
static int  s_count;
static char s_root_made;

static void ring(const char *level_prefix, const char *msg)
{
    char rec[160];
    int n = snprintf(rec, sizeof rec, "%s%s", level_prefix, msg);
    if (n <= 0) return;
    int fd = open("/dev/kmsg", O_WRONLY);
    if (fd < 0) return;
    write(fd, rec, (size_t)n);
    close(fd);
}

static int sd_mounted(void)
{
    struct stat st;
    return stat("/sd", &st) == 0 && S_ISDIR(st.st_mode);
}

static void read_hostname(void)
{
    s_host[0] = '\0';
    int fd = open("/etc/hostname", O_RDONLY);
    if (fd < 0) return;
    ssize_t n = read(fd, s_host, sizeof(s_host) - 1);
    close(fd);
    if (n < 0) n = 0;
    s_host[n] = '\0';
    for (char *p = s_host; *p; p++) {
        if (*p == '\n' || *p == '\r' || *p == ' ') { *p = '\0'; break; }
    }
}

static int load_conf(void)
{
    syslogd_conf_default(&s_conf, s_args.file);

    char path[48];
    if (duneos_conf_find("syslogd", "syslog.conf", "/etc/syslog.conf", path, sizeof path) != 0)
        return 0;

    static char text[CONF_BUF_SIZE];
    int fd = open(path, O_RDONLY);
    if (fd < 0) return 0;
    ssize_t n = read(fd, text, sizeof(text) - 1);
    close(fd);
    if (n <= 0) return 0;
    text[n] = '\0';

    char msg[120];
    if (syslogd_conf_parse(text, &s_conf, msg, sizeof msg) != 0) {
        ring("<3>", msg);
        return -1;
    }
    if (s_conf.n == 0) syslogd_conf_default(&s_conf, s_args.file);
    return 0;
}

static int fs_unlink(const char *path, void *ctx) { (void)ctx; return unlink(path); }
static int fs_rename(const char *from, const char *to, void *ctx) { (void)ctx; return rename(from, to); }

static void make_root(const char *root)
{
    if (s_root_made) return;
    mkdir("/sd/var", 0755);
    mkdir(root, 0755);
    s_root_made = 1;
}

static int64_t wall_of(const syslogd_rec_t *r, const struct timespec *wall, const struct timespec *mono)
{
    if (r->ts_us == 0) return (int64_t)wall->tv_sec;
    int64_t age = (int64_t)mono->tv_sec - (int64_t)(r->ts_us / 1000000u);
    int64_t t = (int64_t)wall->tv_sec - (age > 0 ? age : 0);
    return t < 0 ? 0 : t;
}

/* One record per read(): the kernel refuses (and keeps) a record that does not fit. Worst:
 * 36 B header + 185 B of control bytes escaped x4 + "\n" + " TAG=x\n". */
static void drain_kmsg(int kfd, const char *root)
{
    static char buf[784];
    int fds[SYSLOGD_MAX_RULES];
    for (int i = 0; i < SYSLOGD_MAX_RULES; i++) fds[i] = -1;

    struct timespec wall, mono;
    clock_gettime(CLOCK_REALTIME, &wall);
    clock_gettime(CLOCK_MONOTONIC, &mono);

    int n;
    while ((n = read(kfd, buf, sizeof(buf))) > 0) {
        syslogd_rec_t rec;
        if (syslogd_parse_kmsg(buf, (size_t)n, &rec) != 0) continue;

        char line[256];
        int len = log_format_line(line, sizeof(line) - 1, wall_of(&rec, &wall, &mono), s_host,
                                  rec.tag, -1, rec.text);
        line[len++] = '\n';

        for (int i = 0; i < s_conf.n; i++) {
            if (!syslogd_rule_matches(&s_conf.rule[i], rec.facility, rec.level)) continue;
            if (fds[i] < 0) {
                char path[96];
                if (syslogd_resolve(root, s_conf.rule[i].file, path, sizeof path) != 0) continue;
                fds[i] = open(path, O_WRONLY | O_CREAT | O_APPEND, 0644);
                if (fds[i] < 0) continue;
            }
            write(fds[i], line, (size_t)len);
        }
    }
    for (int i = 0; i < SYSLOGD_MAX_RULES; i++)
        if (fds[i] >= 0) close(fds[i]);
}

static void join(char *out, size_t cap, const char *root, const char *name)
{
    snprintf(out, cap, "%s/%s", root, name);
}

static long file_size(const char *root, const char *name)
{
    char p[96];
    join(p, sizeof p, root, name);
    struct stat st;
    return stat(p, &st) == 0 ? (long)st.st_size : 0;
}

/* A snapshot, so nothing is renamed or unlinked while a readdir() iterator is live. */
static void snapshot(const char *root)
{
    s_count = 0;
    DIR *d = opendir(root);
    if (!d) return;
    struct dirent *e;
    while ((e = readdir(d)) != NULL && s_count < MAX_ENTRIES) {
        if (e->d_name[0] == '.' || strlen(e->d_name) >= NAME_LEN) continue;
        snprintf(s_names[s_count], NAME_LEN, "%s", e->d_name);
        s_count++;
    }
    closedir(d);
}

static void rotate_big(const char *root)
{
    static const syslogd_fsops_t ops = { fs_unlink, fs_rename, NULL };
    for (int i = 0; i < s_count; i++) {
        if (syslogd_is_rotated(s_names[i])) continue;
        if (!syslogd_needs_rotation(file_size(root, s_names[i]), s_args.size_kb)) continue;
        char path[96];
        join(path, sizeof path, root, s_names[i]);
        syslogd_rotate(path, s_args.keep, &ops);
    }
}

static long dir_total(const char *root)
{
    long total = 0;
    for (int i = 0; i < s_count; i++)
        if (s_names[i][0]) total += file_size(root, s_names[i]);
    return total;
}

static void enforce_dir_cap(const char *root)
{
    if (dir_total(root) <= SYSLOGD_DIR_CAP) return;
    for (int i = 0; i < s_count && dir_total(root) > SYSLOGD_DIR_CAP; i++) {
        if (!syslogd_is_rotated(s_names[i])) continue;
        char p[96];
        join(p, sizeof p, root, s_names[i]);
        unlink(p);
        s_names[i][0] = '\0';
    }
}

void app_main(void)
{
    char ab[DUNEOS_EXEC_ARGS_BUF_SIZE];
    char *argv[8];
    char *cwd;
    int argc = duneos_bin_args(ab, sizeof(ab), &cwd, argv, 8);
    if (argc <= 0) { argc = 1; argv[0] = (char *)"syslogd"; }

    if (syslogd_parse_args(argc, argv, &s_args) != 0) {
        if (s_args.bad == '-') duneos_bin_err("syslogd", SYSLOGD_USAGE);
        else duneos_bin_badopt("syslogd", (char)s_args.bad, SYSLOGD_USAGE);
        duneos_exit(SYSLOGD_EXIT_USAGE);
    }

    read_hostname();
    if (load_conf() != 0) duneos_exit(2);

    int kfd = -1;
    for (;;) {
        const char *root = log_root(sd_mounted());
        if (!root) {
            if (kfd >= 0) { close(kfd); kfd = -1; }
            s_root_made = 0;
        } else {
            make_root(root);
            if (kfd < 0) kfd = open("/dev/kmsg", O_RDONLY | O_NONBLOCK);
            if (kfd >= 0) drain_kmsg(kfd, root);
            snapshot(root);
            rotate_big(root);
            snapshot(root);
            enforce_dir_cap(root);
        }
        usleep((unsigned)INTERVAL_S * 1000000u);
    }
}
