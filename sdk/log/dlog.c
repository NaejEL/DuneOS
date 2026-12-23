/*
 * dlog — DuneOS userspace logger. See <duneos/dlog.h> for the contract.
 *
 * Design notes:
 *  - Backend is chosen by stat("/sd"): it succeeds iff the SD card is mounted
 *    (the VFS only registers "/sd" when FatFS mounts), so no kernel query is
 *    needed. With a card the lines go to /sd/var/log/<app>.log, whether or not syslogd
 *    runs; without one there is no file (a log line on the internal flash costs an
 *    erase), and warnings and errors go to the kernel ring through /dev/kmsg.
 *  - open-append-close per line keeps no fd held across calls. The file rotates itself to
 *    <app>.log.0 when it passes DLOG_FILE_CAP, so nothing outside the app bounds it.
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

#define DLOG_MSG_MAX  144
#define DLOG_FILE_CAP (64L * 1024)

/* Nonzero once dlog_open() found the SD backend; read by dlog_sd() in <duneos/dlog.h>. */
int dlog_on_sd;
static char s_who[LOG_NAME_MAX + 12];   /* "" until dlog_open() and after dlog_close() */
static char s_host[LOG_NAME_MAX];
static char s_path[LOG_NAME_MAX + 20];

int dlog_open(const char *app_name)
{
    if (!app_name || !app_name[0]) return -1;

    struct stat st;
    dlog_on_sd = stat("/sd", &st) == 0 && S_ISDIR(st.st_mode);
    if (dlog_on_sd) {
        mkdir("/sd/var", 0755);              /* idempotent; ignore EEXIST */
        mkdir(LOG_ROOT_SD, 0755);
    }
    snprintf(s_path, sizeof(s_path), LOG_ROOT_SD "/%.31s.log", app_name);
    snprintf(s_who, sizeof(s_who), "%.31s[%d]", app_name, (int)getpid());
    log_read_host(s_host, sizeof(s_host));
    return 0;
}

void dlog(dlog_level_t level, const char *fmt, ...)
{
    if (!s_who[0]) return;

    char line[256], *p = line;
    if (dlog_on_sd) {
        struct timespec ts = { 0, 0 };
        clock_gettime(CLOCK_REALTIME, &ts);
        p += log_stamp(line, sizeof line - 1, (uint32_t)ts.tv_sec, s_host, s_who);
    } else {
        if ((unsigned)level > DLOG_WARN) return;
        *p++ = '<';
        *p++ = (char)('3' + level);
        *p++ = '>';
    }

    va_list ap; va_start(ap, fmt);
    int m = vsnprintf(p, DLOG_MSG_MAX, fmt, ap);
    va_end(ap);
    p += m < 0 ? 0 : m < DLOG_MSG_MAX ? m : DLOG_MSG_MAX - 1;

    int fd;
    if (dlog_on_sd) {
        *p++ = '\n';
        fd = open(s_path, O_WRONLY | O_CREAT | O_APPEND, 0644);
        if (fd >= 0 && lseek(fd, 0, SEEK_END) >= DLOG_FILE_CAP) {
            close(fd);
            char old[sizeof s_path + 2];
            snprintf(old, sizeof old, "%s.0", s_path);
            unlink(old);
            rename(s_path, old);
            fd = open(s_path, O_WRONLY | O_CREAT | O_APPEND, 0644);
        }
    } else {
        fd = open("/dev/kmsg", O_WRONLY);
    }
    if (fd < 0) return;
    write(fd, line, (size_t)(p - line));
    close(fd);
}

void dlog_close(void) { s_who[0] = '\0'; }
