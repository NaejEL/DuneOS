/*
 * dlog for a program that keeps no log file: the same calls as dlog.c, with the kernel ring
 * as the one destination. Errors and warnings go there (the kernel tags each record with the
 * writing app's name; syslogd copies it to the card); every other line is dropped, so
 * nothing but a fault ever takes space in the ring, which also keeps the panic output. Used
 * by a one-shot or a service that has nothing to say beyond its faults; an app whose lines
 * belong in its own file uses dlog.c.
 */

#include "duneos/dlog.h"

#include <fcntl.h>
#include <stdarg.h>
#include <stdio.h>
#include <unistd.h>

int dlog_on_sd;

int dlog_open(const char *app_name)
{
    return app_name && app_name[0] ? 0 : -1;
}

void dlog(dlog_level_t level, const char *fmt, ...)
{
    if ((int)level < 0 || level > DLOG_WARN) return;

    char rec[160];
    rec[0] = '<';
    rec[1] = level == DLOG_ERR ? '3' : '4';
    rec[2] = '>';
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

void dlog_close(void) {}
