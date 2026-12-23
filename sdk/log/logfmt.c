#include "duneos/logfmt.h"

#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

/* A 32-bit clock: the line is the date and time of day, not a timestamp, and 32-bit
 * arithmetic keeps the 64-bit division routines out of every app that logs. */
int log_stamp(char *out, size_t cap, uint32_t t, const char *host, const char *who)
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

    int len = snprintf(out, cap, "%.3s %2u %02u:%02u:%02u %s %s: ", MON + m * 3, (unsigned)d + 1u,
                       (unsigned)(sod / 3600u), (unsigned)(sod / 60u % 60u), (unsigned)(sod % 60u),
                       host, who);
    return (size_t)len >= cap ? (int)cap - 1 : len;
}

ssize_t log_slurp(const char *path, char *buf, size_t cap)
{
    ssize_t n = -1;
    int fd = open(path, O_RDONLY);
    if (fd >= 0) {
        n = read(fd, buf, cap - 1);
        close(fd);
    }
    buf[n > 0 ? n : 0] = '\0';
    return n;
}

void log_read_host(char *host, size_t cap)
{
    log_slurp("/etc/hostname", host, cap);
    size_t i = 0;
    while (host[i] > ' ') i++;
    if (i == 0) memcpy(host, "duneos", sizeof "duneos");
    else host[i] = '\0';
}

static const char *rot_name(char *b, const char *path, int i)
{
    if (i < 0) return path;
    snprintf(b, LOG_PATH_MAX, "%s.%d", path, i);
    return b;
}

int log_rotate(const char *path, int keep)
{
    if (keep <= 0) return unlink(path);
    char from[LOG_PATH_MAX], to[LOG_PATH_MAX];
    unlink(rot_name(to, path, keep - 1));
    for (int i = keep - 1; i >= 0; i--)
        if (rename(rot_name(from, path, i - 1), rot_name(to, path, i)) != 0 && i == 0) return -1;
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
