/*
 * dlog — DuneOS userspace logger. See <duneos/dlog.h> for the contract.
 *
 * Design notes:
 *  - Backend is chosen by stat("/sd"): it succeeds iff the SD card is mounted
 *    (the VFS only registers "/sd" when FatFS mounts), so no kernel query is
 *    needed. With a card the lines go to /sd/var/log/<app>.log; without one there is
 *    no file (a log line on the internal flash costs an erase), and warnings and
 *    errors go to the kernel ring through /dev/kmsg.
 *  - open-append-close per line keeps no fd held across calls, so `syslogd`
 *    can rename/rotate the file at any time without racing us.
 *  - Stack buffers only (no static line buffer) — a captured app passing a
 *    static-BSS pointer to write() trips the kernel's pointer validation.
 */

#include "duneos/dlog.h"
#include "logfmt.c"

#include <fcntl.h>
#include <unistd.h>
#include <string.h>
#include <stdio.h>
#include <stdarg.h>
#include <time.h>
#include <sys/stat.h>

#define DLOG_MSG_MAX 144

static int  s_ready;
/* Nonzero once dlog_open() found the SD backend; read by dlog_sd() in <duneos/dlog.h>. */
int dlog_on_sd;
static char s_app[LOG_NAME_MAX];
static char s_host[LOG_NAME_MAX];
static char s_path[96];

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

int dlog_open(const char *app_name)
{
    if (!app_name || !app_name[0]) return -1;

    struct stat st;
    dlog_on_sd = stat("/sd", &st) == 0 && S_ISDIR(st.st_mode);
    const char *root = log_root(dlog_on_sd);
    s_path[0] = '\0';
    if (root) {
        mkdir("/sd/var", 0755);              /* idempotent; ignore EEXIST */
        mkdir(root, 0755);
        snprintf(s_path, sizeof(s_path), "%s/%s.log", root, app_name);
    }

    snprintf(s_app, sizeof(s_app), "%s", app_name);
    read_hostname();
    s_ready = 1;
    return 0;
}

static void to_ring(dlog_level_t level, const char *msg)
{
    const char *prefix = log_ring_prefix((int)level);
    if (!prefix) return;

    char rec[DLOG_MSG_MAX + 8];
    int n = snprintf(rec, sizeof(rec), "%s%s", prefix, msg);
    if (n <= 0) return;
    int fd = open("/dev/kmsg", O_WRONLY);
    if (fd < 0) return;
    write(fd, rec, (size_t)n);
    close(fd);
}

void dlog(dlog_level_t level, const char *fmt, ...)
{
    if (!s_ready) return;
    if ((int)level < 0 || level > DLOG_DEBUG) level = DLOG_INFO;

    char msg[DLOG_MSG_MAX];
    va_list ap; va_start(ap, fmt);
    int m = vsnprintf(msg, sizeof(msg), fmt, ap);
    va_end(ap);
    if (m < 0) return;

    if (!s_path[0]) {
        to_ring(level, msg);
        return;
    }

    struct timespec ts = { 0, 0 };
    clock_gettime(CLOCK_REALTIME, &ts);

    char line[256];
    int len = log_format_line(line, sizeof(line) - 1, (int64_t)ts.tv_sec, s_host, s_app,
                              (int)getpid(), msg);
    line[len++] = '\n';

    int fd = open(s_path, O_WRONLY | O_CREAT | O_APPEND, 0644);
    if (fd < 0) return;
    write(fd, line, (size_t)len);
    close(fd);
}

void dlog_close(void) { s_ready = 0; }
