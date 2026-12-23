#include "duneos/logfmt.h"

#include <stdio.h>

const char *log_root(int sd_mounted)
{
    return sd_mounted ? LOG_ROOT_SD : NULL;
}

/* A 32-bit clock: the line is the date and time of day, not a timestamp, and 32-bit
 * arithmetic keeps the 64-bit division routines out of every app that logs. */
int log_format_line(char *out, size_t cap, int64_t unix_sec, const char *host,
                    const char *tag, int pid, const char *msg)
{
    static const char MON[] = "JanFebMarAprMayJunJulAugSepOctNovDec";
    if (!out || cap == 0) return 0;
    uint32_t t = unix_sec < 0 ? 0 : unix_sec > 0xffffffffLL ? 0xffffffffu : (uint32_t)unix_sec;

    /* Days since 1970-01-01 to a civil date (proleptic Gregorian). */
    uint32_t z = t / 86400u + 719468u;
    uint32_t sod = t % 86400u;
    uint32_t doe = z % 146097u;
    uint32_t yoe = (doe - doe / 1460u + doe / 36524u - doe / 146096u) / 365u;
    uint32_t doy = doe - (365u * yoe + yoe / 4u - yoe / 100u);
    uint32_t mp = (5u * doy + 2u) / 153u;
    uint32_t mon = mp < 10u ? mp + 2u : mp - 10u;

    char who[LOG_NAME_MAX + 12];
    if (!tag || !tag[0]) tag = "-";
    if (pid < 0) snprintf(who, sizeof who, "%s", tag);
    else         snprintf(who, sizeof who, "%s[%d]", tag, pid);

    int n = snprintf(out, cap, "%.3s %2u %02u:%02u:%02u %s %s: %s", MON + mon * 3,
                     (unsigned)(doy - (153u * mp + 2u) / 5u + 1u), (unsigned)(sod / 3600u),
                     (unsigned)(sod / 60u % 60u), (unsigned)(sod % 60u),
                     host && host[0] ? host : "duneos", who, msg ? msg : "");
    if (n < 0) {
        out[0] = '\0';
        return 0;
    }
    return (size_t)n >= cap ? (int)cap - 1 : n;
}

const char *log_ring_prefix(int level)
{
    if (level == 0) return "<3>";
    if (level == 1) return "<4>";
    return NULL;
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
