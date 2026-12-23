#include "reboot_cli.h"

#include <stddef.h>
#include <string.h>

int reboot_parse(int argc, char **argv, reboot_args_t *a, const char **bad_arg)
{
    a->download = 0;
    a->delay_s = 0;
    *bad_arg = NULL;
    int i = 1;
    for (; i < argc; i++) {
        const char *s = argv[i];
        if (s[0] != '-' || !s[1]) break;
        if (strcmp(s, "--") == 0) { i++; break; }
        for (const char *f = s + 1; *f; f++) {
            if (*f == 'f') continue;
            if (*f != 'd') return *f;
            const char *num = f[1] ? f + 1 : (i + 1 < argc ? argv[++i] : "");
            int v = 0;
            if (!*num) { *bad_arg = num; return 'd'; }
            for (const char *p = num; *p; p++) {
                if (*p < '0' || *p > '9' || v > REBOOT_DELAY_MAX) { *bad_arg = num; return 'd'; }
                v = v * 10 + (*p - '0');
            }
            if (v > REBOOT_DELAY_MAX) { *bad_arg = num; return 'd'; }
            a->delay_s = v;
            break;
        }
    }
    if (i < argc) {
        if (strcmp(argv[i], "download") != 0 || i + 1 < argc) {
            *bad_arg = argv[i];
            return '-';
        }
        a->download = 1;
    }
    return 0;
}
