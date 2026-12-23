#include "telnetd_args.h"

#include <errno.h>
#include <string.h>

int telnetd_parse_args(int argc, char **argv, telnetd_args_t *a)
{
    a->port = TELNETD_DEFAULT_PORT;
    a->bad  = 0;

    for (int i = 1; i < argc; i++) {
        const char *o = argv[i];
        if (o[0] != '-' || o[1] == '\0' || o[2] != '\0') {
            a->bad = o[0] == '-' && o[1] ? o[1] : '-';
            return -EINVAL;
        }
        if (o[1] == 'F') continue;
        if (o[1] != 'p' && o[1] != 'l') {
            a->bad = o[1];
            return -EINVAL;
        }
        if (i + 1 >= argc) {
            a->bad = '-';
            return -EINVAL;
        }
        const char *v = argv[++i];
        if (o[1] == 'l') {
            if (strcmp(v, TELNETD_LOGIN_SHELL) != 0) { a->bad = 'l'; return -EINVAL; }
            continue;
        }
        int port = 0;
        if (!*v) { a->bad = 'p'; return -EINVAL; }
        for (; *v; v++) {
            if (*v < '0' || *v > '9') { a->bad = 'p'; return -EINVAL; }
            port = port * 10 + (*v - '0');
            if (port > 65535) { a->bad = 'p'; return -EINVAL; }
        }
        if (port < 1) { a->bad = 'p'; return -EINVAL; }
        a->port = port;
    }
    return 0;
}
