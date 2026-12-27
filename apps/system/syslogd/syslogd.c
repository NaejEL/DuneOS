/*
 * syslogd — the system logger, BusyBox syslogd's name and flags (ADR 038, ADR 083).
 *
 * Drains the kernel log (/dev/kmsg) into /var/log files by the rules of /etc/syslog.conf
 * (override: /data/syslogd/syslog.conf). A file that reaches -s KiB rotates to
 * <file>.0 ... <file>.(N-1), N = -b. The apps' own files (<app>.log) are not its business:
 * dlog rotates them.
 *
 * Logs live on the card (/sd/var/log) or nowhere: without one the daemon idles, because a
 * log line on the internal flash costs an erase. The line format and the rotation are in
 * sdk/log/logfmt.c, the command line, the configuration and the record parser in
 * syslogd_cli.c, which the host suite tests.
 *
 * No /dev/log: DuneOS has no AF_UNIX datagram socket, so apps keep writing through dlog,
 * which emits the same line format.
 */

#include <errno.h>
#include <unistd.h>
#include <fcntl.h>
#include <stdbool.h>
#include <string.h>
#include <stdio.h>
#include <time.h>
#include <sys/stat.h>

#include <duneos/bin_args.h>
#include <duneos/libdune.h>
#include <duneos/logfmt.h>

#include "syslogd_cli.h"

extern int usleep(unsigned int useconds);

#define INTERVAL_S 30

static syslogd_args_t s_args;
static syslogd_conf_t s_conf;
static char s_host[LOG_NAME_MAX];

__attribute__((noinline)) static void die(const char *msg, int code)
{
    duneos_bin_err("syslogd", msg);
    duneos_exit(code);
}

/* syslog.conf: the data copy, else the board's. A refusal is one line on stderr, naming the
 * line of the file. */
static void load_conf(void)
{
    static char text[400];
    if (log_slurp("/data/syslogd/syslog.conf", text, sizeof text) < 0)
        log_slurp("/etc/syslog.conf", text, sizeof text);
    char msg[100];
    if (text[0] && syslogd_conf_parse(text, &s_conf, msg, sizeof msg) != 0) die(msg, 2);
    if (s_conf.n == 0) syslogd_conf_default(&s_conf, s_args.file);
}

/* One /dev/kmsg record per read(): the kernel refuses (and keeps) a record that does not fit.
 * Worst: 36 B header + 184 B of control bytes escaped x4 + "\n" + " TAG=x\n". */
static char s_buf[784];

static uint32_t now_s(void)
{
    struct timespec wall;
    clock_gettime(CLOCK_REALTIME, &wall);
    return (uint32_t)wall.tv_sec;
}

static void put_line(const syslogd_rec_t *rec, uint32_t now)
{
    char line[256];
    int len = log_stamp(line, 192, now, s_host, rec->tag);
    int room = (int)sizeof line - 1 - len;
    int k = snprintf(line + len, (size_t)room, "%s", rec->text);
    len += k < room ? k : room - 1;
    line[len++] = '\n';

    for (int i = 0; i < s_conf.n; i++) {
        if (!syslogd_rule_matches(&s_conf.rule[i], rec->facility, rec->level)) continue;
        const char *file = s_conf.rule[i].file;
        int fd = open(file, O_WRONLY | O_CREAT | O_APPEND, 0644);
        if (fd < 0) continue;
        write(fd, line, (size_t)len);
        off_t size = lseek(fd, 0, SEEK_END);
        close(fd);
        if (syslogd_needs_rotation((long)size, s_args.size_kb)) log_rotate(file, s_args.keep);
    }
}

/* The log of the boot before this one, when the kernel kept it: why the board restarted. Its
 * lines carry their own time and no level, so they are kern.info of the tag "kernel". */
static void copy_previous_boot(void)
{
    const uint32_t now = now_s();
    int fd = open("/sys/fs/pstore/console-ramoops-0", O_RDONLY);
    if (fd < 0) return;
    syslogd_rec_t rec = { SYSLOGD_FAC_KERN, 6, "kernel", "--- the previous boot's last messages ---" };
    put_line(&rec, now);
    size_t have = 0;
    int n;
    while ((n = read(fd, s_buf + have, sizeof(s_buf) - 1 - have)) > 0) {
        have += (size_t)n;
        char *line = s_buf;
        for (;;) {
            char *nl = memchr(line, '\n', have);
            if (!nl && (line != s_buf || have < sizeof(s_buf) - 1)) break;
            size_t len = nl ? (size_t)(nl - line) : have;
            line[len] = '\0';
            rec.text = line;
            put_line(&rec, now);
            line += len + (nl != NULL);
            have -= len + (nl != NULL);
        }
        memmove(s_buf, line, have);
    }
    close(fd);
    rec.text = "--- this boot ---";
    put_line(&rec, now);
}

static void drain_kmsg(int kfd)
{
    const uint32_t now = now_s();
    int n;
    while ((n = read(kfd, s_buf, sizeof(s_buf) - 1)) > 0) {
        s_buf[n] = '\0';
        syslogd_rec_t rec;
        if (syslogd_parse_kmsg(s_buf, (size_t)n, &rec) == 0) put_line(&rec, now);
    }
}

void app_main(void)
{
    char ab[DUNEOS_EXEC_ARGS_BUF_SIZE];
    char *argv[8];
    int argc = duneos_bin_args_flags(ab, sizeof(ab), argv, 8);
    if (argc < 0) { argc = 2; argv[1] = (char *)"-"; }
    if (argc == 0) argc = 1;

    if (syslogd_parse_args(argc, argv, &s_args) != 0) die(SYSLOGD_USAGE, SYSLOGD_EXIT_USAGE);

    log_read_host(s_host, sizeof s_host);
    load_conf();

    int kfd = open("/dev/kmsg", O_RDONLY | O_NONBLOCK);
    bool first = true;
    for (;;) {
        if (kfd >= 0 && (mkdir("/sd/var", 0755) == 0 || errno == EEXIST)) {
            mkdir(LOG_ROOT_SD, 0755);
            if (first) copy_previous_boot();
            first = false;
            drain_kmsg(kfd);
        }
        usleep((unsigned)INTERVAL_S * 1000000u);
    }
}
