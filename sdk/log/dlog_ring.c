/*
 * dlog for a resident daemon: the same calls as dlog.c, with the kernel ring as the one
 * destination. The kernel tags each record with the writing app's name and syslogd, which
 * drains /dev/kmsg into /sd/var/log/messages, formats it as a syslog line there, so the
 * daemon carries neither the line formatter nor a log file of its own. Errors and warnings
 * always go; an info line only when a card is mounted to keep it, as dlog.c does.
 */

#include "duneos/dlog.h"

#include <fcntl.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

int dlog_on_sd;
static int s_ready;

int dlog_open(const char *app_name)
{
    if (!app_name || !app_name[0]) return -1;
    struct stat st;
    dlog_on_sd = stat("/sd", &st) == 0 && S_ISDIR(st.st_mode);
    s_ready = 1;
    return 0;
}

void dlog(dlog_level_t level, const char *fmt, ...)
{
    if (!s_ready || (int)level < 0 || level > DLOG_INFO || (level == DLOG_INFO && !dlog_on_sd))
        return;

    char rec[160];
    memcpy(rec, "<3><4><6>" + 3 * (int)level, 3);
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(rec + 3, sizeof rec - 3, fmt, ap);
    va_end(ap);
    if (n < 0) return;

    int fd = open("/dev/kmsg", O_WRONLY);
    if (fd < 0) return;
    write(fd, rec, (size_t)n + 3 < sizeof rec ? (size_t)n + 3 : sizeof rec - 1);
    close(fd);
}

void dlog_close(void) { s_ready = 0; }
