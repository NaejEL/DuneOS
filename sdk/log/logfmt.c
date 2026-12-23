#include "duneos/logfmt.h"

#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

/* A 32-bit clock: the line is the date and time of day, not a timestamp, and 32-bit
 * arithmetic keeps the 64-bit division routines out of every app that logs. */
int log_format_line(char *out, size_t cap, uint32_t t, const char *host, const char *who,
                    const char *msg)
{
    static const char MON[] = "JanFebMarAprMayJunJulAugSepOctNovDec";
    static const uint8_t DAYS[12] = { 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31 };

    uint32_t d = t / 86400u, y = 1970u, n, m = 0, dm;
    for (;;) {
        n = 365u + ((y % 4u == 0 && y % 100u != 0) || y % 400u == 0);
        if (d < n) break;
        d -= n;
        y++;
    }
    for (;; m++) {
        dm = DAYS[m] + (m == 1 && n == 366u);
        if (d < dm) break;
        d -= dm;
    }
    uint32_t sod = t % 86400u;

    int len = snprintf(out, cap, "%.3s %2u %02u:%02u:%02u %s %s: %s", MON + m * 3, (unsigned)d + 1u,
                       (unsigned)(sod / 3600u), (unsigned)(sod / 60u % 60u), (unsigned)(sod % 60u),
                       host, who, msg);
    return len < 0 ? 0 : (size_t)len >= cap ? (int)cap - 1 : len;
}

void log_who(char *out, size_t cap, const char *tag, int pid)
{
    if (pid < 0) snprintf(out, cap, "%s", tag);
    else snprintf(out, cap, "%s[%d]", tag, pid);
}

void log_read_host(char *host, size_t cap)
{
    ssize_t n = 0;
    int fd = open("/etc/hostname", O_RDONLY);
    if (fd >= 0) {
        n = read(fd, host, cap - 1);
        close(fd);
    }
    ssize_t i = 0;
    while (i < n && host[i] > ' ') i++;
    if (i == 0) memcpy(host, "duneos", sizeof "duneos");
    else host[i] = '\0';
}

int log_rotate(const char *path, int keep)
{
    if (keep <= 0) return unlink(path);
    size_t n = strlen(path);
    char from[LOG_PATH_MAX], to[LOG_PATH_MAX];
    memcpy(from, path, n);
    memcpy(to, path, n);
    from[n] = to[n] = '.';
    from[n + 2] = to[n + 2] = '\0';
    to[n + 1] = (char)('0' + keep - 1);
    unlink(to);
    for (int i = keep - 1; i >= 0; i--) {
        to[n + 1] = (char)('0' + i);
        from[n + 1] = (char)('0' + i - 1);
        if (rename(i ? from : path, to) != 0 && i == 0) return -1;
    }
    return 0;
}

int log_repeat_failed(log_repeat_t *r)
{
    if (r->streak <= LOG_REPEAT_LIMIT) r->streak++;
    return r->streak <= LOG_REPEAT_LIMIT;
}

int log_repeat_ok(log_repeat_t *r)
{
    int had = r->streak > 0;
    r->streak = 0;
    return had;
}
