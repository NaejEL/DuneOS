#include "ntpd_conf.h"

#include <errno.h>
#include <stdio.h>
#include <string.h>

static int add_server(ntpd_servers_t *s, const char *host)
{
    size_t n = strlen(host);
    if (n == 0 || n >= NTPD_HOST_MAX || s->n >= NTPD_MAX_SERVERS) return -1;
    memcpy(s->host[s->n++], host, n + 1);
    return 0;
}

int ntpd_parse_args(int argc, char **argv, ntpd_args_t *a)
{
    memset(a, 0, sizeof *a);
    for (int i = 1; i < argc; i++) {
        const char *o = argv[i];
        if (o[0] != '-' || o[1] == '\0' || o[2] != '\0') {
            a->bad = o[0] == '-' && o[1] ? o[1] : '-';
            return -EINVAL;
        }
        if (o[1] == 'n') continue;
        if (o[1] == 'q') { a->quit = 1; continue; }
        if (o[1] != 'p') { a->bad = o[1]; return -EINVAL; }
        if (i + 1 >= argc || add_server(&a->peers, argv[++i]) != 0) {
            a->bad = '-';
            return -EINVAL;
        }
    }
    return 0;
}

int ntpd_conf_parse(const char *text, ntpd_servers_t *s, char *msg, size_t msgcap)
{
    s->n = 0;
    int line_no = 0;
    const char *p = text;
    while (*p) {
        line_no++;
        char line[96];
        size_t n = 0;
        int too_long = 0;
        while (*p && *p != '\n') {
            if (n + 1 < sizeof line) line[n++] = *p;
            else too_long = 1;
            p++;
        }
        if (*p == '\n') p++;
        line[n] = '\0';

        char *w = line;
        while (*w == ' ' || *w == '\t') w++;
        if (*w == '\0' || *w == '#' || *w == '\r') continue;
        if (too_long) {
            snprintf(msg, msgcap, "ntp.conf: line %d: line too long", line_no);
            return -EINVAL;
        }

        char *kw_end = w;
        while (*kw_end && *kw_end != ' ' && *kw_end != '\t' && *kw_end != '\r') kw_end++;
        char kw[24];
        size_t kl = (size_t)(kw_end - w);
        if (kl >= sizeof kw) kl = sizeof kw - 1;
        memcpy(kw, w, kl);
        kw[kl] = '\0';

        if (strcmp(kw, "server") != 0) {
            snprintf(msg, msgcap, "ntp.conf: line %d: unsupported keyword '%s'", line_no, kw);
            return -EINVAL;
        }

        char *host = kw_end;
        while (*host == ' ' || *host == '\t') host++;
        char *h_end = host;
        while (*h_end && *h_end != ' ' && *h_end != '\t' && *h_end != '\r') h_end++;
        char *opt = h_end;
        while (*opt == ' ' || *opt == '\t') opt++;
        char *opt_end = opt;
        while (*opt_end && *opt_end != ' ' && *opt_end != '\t' && *opt_end != '\r') opt_end++;
        char *rest = opt_end;
        while (*rest == ' ' || *rest == '\t' || *rest == '\r') rest++;
        *h_end = '\0';
        *opt_end = '\0';

        if (*host == '\0') {
            snprintf(msg, msgcap, "ntp.conf: line %d: server needs a host", line_no);
            return -EINVAL;
        }
        if ((*opt && strcmp(opt, "iburst") != 0) || *rest) {
            snprintf(msg, msgcap, "ntp.conf: line %d: unsupported server option '%s'", line_no,
                     *opt && strcmp(opt, "iburst") != 0 ? opt : rest);
            return -EINVAL;
        }
        if (add_server(s, host) != 0) {
            snprintf(msg, msgcap, "ntp.conf: line %d: too many servers or host too long", line_no);
            return -EINVAL;
        }
    }
    return 0;
}

void ntpd_servers_pick(const ntpd_servers_t *peers, const ntpd_servers_t *file, ntpd_servers_t *out)
{
    memset(out, 0, sizeof *out);
    const ntpd_servers_t *src = peers->n > 0 ? peers : file;
    if (src->n > 0) {
        *out = *src;
        return;
    }
    add_server(out, NTPD_DEFAULT_SERVER);
}

int ntpd_link_up(const ntpd_iface_t *ifs, int n)
{
    for (int i = 0; i < n; i++)
        if (ifs[i].has_default_route) return 1;
    return 0;
}
