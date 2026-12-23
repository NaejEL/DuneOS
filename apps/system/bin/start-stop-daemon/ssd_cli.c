#include "ssd_cli.h"

#include <stdio.h>
#include <string.h>

static int refuse(char *msg, size_t n, const char *text)
{
    snprintf(msg, n, "%s", text);
    return -1;
}

int ssd_parse(int argc, char **argv, ssd_req_t *r, char *msg, size_t n)
{
    int start = 0, detach = 0;
    r->exec  = NULL;
    r->args  = NULL;
    r->nargs = 0;

    int i = 1;
    for (; i < argc; i++) {
        const char *a = argv[i];
        if (strcmp(a, "--") == 0) { i++; break; }
        if (a[0] != '-' || !a[1]) return refuse(msg, n, SSD_USAGE);
        for (const char *f = a + 1; *f; f++) {
            if (*f == 'S') start = 1;
            else if (*f == 'b') detach = 1;
            else if (*f == 'x') {
                if (f[1]) r->exec = f + 1;
                else if (i + 1 < argc) r->exec = argv[++i];
                else return refuse(msg, n, SSD_USAGE);
                break;
            } else {
                snprintf(msg, n, "start-stop-daemon: -%c is not supported", *f);
                return -1;
            }
        }
    }
    if (start && !detach) return refuse(msg, n, "start-stop-daemon: -S without -b is not supported");
    if (!start || !r->exec || !r->exec[0]) return refuse(msg, n, SSD_USAGE);
    r->args  = argv + i;
    r->nargs = argc - i;
    return 0;
}

void ssd_name(const char *exec, char *out, size_t n)
{
    const char *base = strrchr(exec, '/');
    base = base ? base + 1 : exec;
    size_t len = strlen(base);
    if (len >= 4 && strcmp(base + len - 4, ".dap") == 0) len -= 4;
    if (len >= n) len = n ? n - 1 : 0;
    memcpy(out, base, len);
    if (n) out[len] = '\0';
}

void ssd_running_msg(const char *exec, int pid, char *out, size_t n)
{
    snprintf(out, n, "%s is already running\r\n%d", exec, pid);
}
