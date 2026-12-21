/*
 * dlog — DuneOS userspace logger. See <duneos/dlog.h> for the contract.
 *
 * Design notes:
 *  - Backend is chosen by stat("/sd"): it succeeds iff the SD card is mounted
 *    (the VFS only registers "/sd" when FatFS mounts), so no kernel query is
 *    needed. SD wins (space + spares the internal flash); /log is the fallback.
 *  - open-append-close per line keeps no fd held across calls, so the `logd`
 *    daemon can rename/rotate the file at any time without racing us.
 *  - Stack buffers only (no static line buffer) — a captured app passing a
 *    static-BSS pointer to write() trips the kernel's pointer validation.
 */

#include "duneos/dlog.h"

#include <fcntl.h>
#include <unistd.h>
#include <string.h>
#include <stdio.h>
#include <stdarg.h>
#include <time.h>
#include <sys/stat.h>

/* On the internal flash a write can suspend the cache of both cores for the length of a sector
 * erase, which a real-time thread in another app feels (BALA-NET-01). The fallback therefore
 * writes one line per gap and counts what it held back; the SD backend is not limited. */
#ifndef DLOG_FLASH_MIN_GAP_S
#define DLOG_FLASH_MIN_GAP_S 30
#endif
static int      s_ready;
static time_t   s_flash_next;
static unsigned s_flash_held;
/* Nonzero once dlog_open() found the SD backend; read by dlog_sd() in <duneos/dlog.h>. */
int dlog_on_sd;
static char s_app[32];
static char s_path[96];

int dlog_open(const char *app_name)
{
    if (!app_name || !app_name[0]) return -1;

    struct stat st;
    dlog_on_sd = stat("/sd", &st) == 0 && S_ISDIR(st.st_mode);
    const char *base = dlog_on_sd ? "/sd/log" : "/log";
    mkdir(base, 0755);                       /* idempotent; ignore EEXIST */

    snprintf(s_app,  sizeof(s_app),  "%s", app_name);
    snprintf(s_path, sizeof(s_path), "%s/%s.log", base, app_name);
    s_ready = 1;
    s_flash_next = 0;
    s_flash_held = 0;
    return 0;
}

void dlog(dlog_level_t level, const char *fmt, ...)
{
    if (!s_ready) return;
    if ((int)level < 0 || level > DLOG_DEBUG) level = DLOG_INFO;

    static const char LC[] = { 'E', 'W', 'I', 'D' };

    char line[256];
    struct timespec ts = { 0, 0 };
    clock_gettime(CLOCK_MONOTONIC, &ts);

    unsigned held = 0;
    if (!dlog_on_sd) {
        if (ts.tv_sec < s_flash_next) {
            s_flash_held++;
            return;
        }
        held = s_flash_held;
        s_flash_held = 0;
        s_flash_next = ts.tv_sec + DLOG_FLASH_MIN_GAP_S;
    }

    int n = snprintf(line, sizeof(line), "[%lu.%03lu] %c %s: ",
                     (unsigned long)ts.tv_sec,
                     (unsigned long)(ts.tv_nsec / 1000000),
                     LC[level], s_app);
    if (n < 0) return;                       /* the prefix is at most 52 bytes */
    if (held) n += snprintf(line + n, sizeof(line) - (size_t)n, "(+%u held back) ", held);

    int rem = (int)sizeof(line) - n - 1;     /* leave room for '\n' */
    va_list ap; va_start(ap, fmt);
    int m = vsnprintf(line + n, rem + 1, fmt, ap);
    va_end(ap);
    if (m < 0) m = 0;
    if (m > rem) m = rem;                     /* truncated to fit */

    int len = n + m;
    line[len++] = '\n';

    int fd = open(s_path, O_WRONLY | O_CREAT | O_APPEND, 0644);
    if (fd < 0) return;
    write(fd, line, len);
    close(fd);
}

void dlog_close(void)
{
    if (s_ready && !dlog_on_sd && s_flash_held) {
        s_flash_next = 0;
        dlog(DLOG_INFO, "closed");
    }
    s_ready = 0;
}
