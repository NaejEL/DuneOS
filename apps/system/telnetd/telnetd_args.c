#include "telnetd_args.h"

#include <errno.h>
#include <string.h>

int telnetd_parse_args(int argc, char **argv, telnetd_args_t *a)
{
    a->port = TELNETD_DEFAULT_PORT;
    a->bad  = 0;

    for (int i = 1; i < argc; i++) {
        const char *o = argv[i], *v = i + 1 < argc ? argv[i + 1] : "";
        char f = o[0] == '-' && o[1] && !o[2] ? o[1] : 0;
        if (f == 'F') continue;
        if (f == 'l' && strcmp(v, TELNETD_LOGIN_SHELL) == 0) {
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
