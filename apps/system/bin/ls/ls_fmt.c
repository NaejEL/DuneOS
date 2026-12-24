#ifndef _DEFAULT_SOURCE
#define _DEFAULT_SOURCE   /* DT_REG and DT_DIR of <dirent.h> */
#endif

#include "ls_fmt.h"

#include <dirent.h>
#include <stdio.h>
#include <string.h>

int ls_parse(int argc, char **argv, ls_opts_t *o, int *first)
{
    memset(o, 0, sizeof *o);
    int i = 1;
    for (; i < argc; i++) {
        const char *a = argv[i];
        if (a[0] != '-' || !a[1]) break;
        if (strcmp(a, "--") == 0) { i++; break; }
        for (const char *f = a + 1; *f; f++) {
            switch (*f) {
            case '1': break;
            case 'a': o->all = 1; break;
            case 'l': o->lng = 1; break;
            case 'h': o->human = 1; break;
            case 'p': o->slash = 1; break;
            case 'F': o->classify = 1; break;
            default: return *f;
            }
        }
    }
    *first = i;
    return 0;
}

int ls_needs_stat(const ls_opts_t *o, int d_type)
{
    if (d_type != DT_REG && d_type != DT_DIR) return 1;
    return o->lng || (o->classify && d_type == DT_REG);
}

static void human(uint64_t bytes, char out[24])
{
    static const char suffix[] = "BKMGT";
    unsigned i = 0;
    uint64_t div = 1;
    while (bytes / div >= 1024 && suffix[i + 1]) {
        div *= 1024;
        i++;
    }
    if (i == 0) {
        snprintf(out, 24, "%lu", (unsigned long)bytes);
        return;
    }
    uint64_t whole = bytes / div, tenth = (bytes * 10 / div) % 10;
    if (whole < 10) snprintf(out, 24, "%lu.%lu%c", (unsigned long)whole, (unsigned long)tenth, suffix[i]);
    else            snprintf(out, 24, "%lu%c", (unsigned long)whole, suffix[i]);
}

static void date(int64_t t, char out[16])
{
    static const char *const month[] = { "Jan", "Feb", "Mar", "Apr", "May", "Jun",
                                         "Jul", "Aug", "Sep", "Oct", "Nov", "Dec" };
    if (t < 0) t = 0;
    int64_t days = t / 86400, rem = t % 86400;
    /* civil-from-days, proleptic Gregorian */
    days += 719468;
    int64_t doe = days % 146097;
    int64_t yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    int64_t doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    int64_t mp = (5 * doy + 2) / 153;
    int day = (int)(doy - (153 * mp + 2) / 5 + 1);
    int mon = (int)(mp < 10 ? mp + 3 : mp - 9);
    snprintf(out, 16, "%s %2d %02d:%02d", month[mon - 1], day, (int)(rem / 3600), (int)(rem % 3600 / 60));
}

void ls_format(const ls_opts_t *o, const char *name, int is_dir, int is_exec, uint64_t size,
               int64_t mtime, char *out, size_t cap)
{
    const char *suffix = "";
    if (is_dir && (o->slash || o->classify)) suffix = "/";
    else if (!is_dir && is_exec && o->classify) suffix = "*";

    if (!o->lng) {
        snprintf(out, cap, "%s%s", name, suffix);
        return;
    }
    char sz[24], when[16];
    if (o->human) human(size, sz);
    else snprintf(sz, sizeof sz, "%lu", (unsigned long)size);
    date(mtime, when);
    const char *mode = is_dir ? "drwxr-xr-x" : is_exec ? "-rwxr-xr-x" : "-rw-r--r--";
    snprintf(out, cap, "%s %2d %-8s %-8s %8s %s %s%s", mode, 1, "root", "root", sz, when, name, suffix);
}
