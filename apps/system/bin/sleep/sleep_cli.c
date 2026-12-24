#include "sleep_cli.h"

#include <stdint.h>
#define SLEEP_MAX_MS ((uint64_t)10 * 365 * 86400 * 1000)

static int one(const char *s, uint64_t *ms)
{
    uint64_t whole = 0, frac_ms = 0, scale = 100;
    int digits = 0;

    for (; *s >= '0' && *s <= '9'; s++, digits++) {
        whole = whole * 10 + (uint64_t)(*s - '0');
        if (whole > SLEEP_MAX_MS) return -1;
    }
    if (*s == '.') {
        for (s++; *s >= '0' && *s <= '9'; s++, digits++) {
            frac_ms += (uint64_t)(*s - '0') * scale;
            scale /= 10;
        }
    }
    if (!digits) return -1;

    uint64_t unit = 1000;
    switch (*s) {
    case '\0':
    case 's': break;
    case 'm': unit = 60 * 1000; break;
    case 'h': unit = 3600 * 1000; break;
    case 'd': unit = 86400 * 1000; break;
    default:  return -1;
    }
    if (*s && s[1]) return -1;

    uint64_t v = whole * unit + frac_ms * unit / 1000;
    if (v > SLEEP_MAX_MS || *ms + v > SLEEP_MAX_MS) return -1;
    *ms += v;
    return 0;
}

int sleep_parse(int argc, char **argv, uint64_t *ms)
{
    *ms = 0;
    if (argc < 2) return -1;
    for (int i = 1; i < argc; i++)
        if (one(argv[i], ms) != 0) return -1;
    return 0;
}
