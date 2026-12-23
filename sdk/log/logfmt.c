#include "duneos/logfmt.h"

#include <stdio.h>

const char *log_root(int sd_mounted)
{
    return sd_mounted ? LOG_ROOT_SD : NULL;
}

/* Days since 1970-01-01 to a civil date (proleptic Gregorian). */
static void civil_from_days(int64_t z, int *month, int *day)
{
    z += 719468;
    int64_t era = (z >= 0 ? z : z - 146096) / 146097;
    int64_t doe = z - era * 146097;
    int64_t yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    int64_t doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    int64_t mp = (5 * doy + 2) / 153;
    *day = (int)(doy - (153 * mp + 2) / 5 + 1);
    *month = (int)(mp < 10 ? mp + 3 : mp - 9);
}

int log_format_line(char *out, size_t cap, int64_t unix_sec, const char *host,
                    const char *tag, int pid, const char *msg)
{
    static const char *const MON[] = { "Jan", "Feb", "Mar", "Apr", "May", "Jun",
                                       "Jul", "Aug", "Sep", "Oct", "Nov", "Dec" };
    if (!out || cap == 0) return 0;
    if (unix_sec < 0) unix_sec = 0;
    if (!host || !host[0]) host = "duneos";
    if (!tag || !tag[0]) tag = "-";
    if (!msg) msg = "";

    int64_t days = unix_sec / 86400;
    int sod = (int)(unix_sec % 86400);
    int month, day;
    civil_from_days(days, &month, &day);

    char who[LOG_NAME_MAX + 12];
    if (pid < 0) snprintf(who, sizeof who, "%s", tag);
    else         snprintf(who, sizeof who, "%s[%d]", tag, pid);

    int n = snprintf(out, cap, "%s %2d %02d:%02d:%02d %s %s: %s", MON[month - 1], day,
                     sod / 3600, (sod / 60) % 60, sod % 60, host, who, msg);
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
    if (r->streak < 0xffffffffu) r->streak++;
    return r->streak <= LOG_REPEAT_LIMIT;
}

int log_repeat_ok(log_repeat_t *r)
{
    int had = r->streak > 0;
    r->streak = 0;
    return had;
}
