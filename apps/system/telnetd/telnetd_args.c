#include "telnetd_args.h"

#include <errno.h>
#include <string.h>

int telnetd_parse_addr(const char *s, uint8_t out[4])
{
    for (int i = 0; i < 4; i++) {
        int digits = 0, v = 0;
        for (; *s >= '0' && *s <= '9' && digits < 4; s++, digits++) v = v * 10 + (*s - '0');
        if (digits == 0 || digits > 3 || v > 255) return -EINVAL;
        out[i] = (uint8_t)v;
        if (i < 3 && *s++ != '.') return -EINVAL;
    }
    return *s ? -EINVAL : 0;
}

int telnetd_parse_args(int argc, char **argv, telnetd_args_t *a)
{
    a->port     = TELNETD_DEFAULT_PORT;
    a->has_addr = 0;
    memset(a->addr, 0, sizeof(a->addr));
    a->bad      = 0;

    for (int i = 1; i < argc; i++) {
        const char *o = argv[i], *v = i + 1 < argc ? argv[i + 1] : "";
        char f = o[0] == '-' && o[1] && !o[2] ? o[1] : 0;
        if (f == 'F') continue;
        if (f == 'l' && strcmp(v, TELNETD_LOGIN_PROG) == 0) {
            i++;
            continue;
        }
        if (f == 'b' && telnetd_parse_addr(v, a->addr) == 0) {
            a->has_addr = 1;
            i++;
            continue;
        }
        if (f == 'p' && *v) {
            int n = 0;
            for (; *v >= '0' && *v <= '9' && n <= 65535; v++) n = n * 10 + (*v - '0');
            if (!*v && n >= 1 && n <= 65535) {
                a->port = n;
                i++;
                continue;
            }
        }
        a->bad = f ? f : '-';
        return -EINVAL;
    }
    return 0;
}
