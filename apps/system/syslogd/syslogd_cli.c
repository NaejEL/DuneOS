#include "syslogd_cli.h"

#include <duneos/logfmt.h>

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int syslogd_file_ok(const char *name)
{
    const char *p = name;
    for (const char *d = SYSLOGD_LOG_DIR; *d; d++, p++)
        if (*p != *d) return 0;
    if (*p == '\0' || *p == '.') return 0;
    for (; *p; p++)
        if (*p == '/') return 0;
    return p - name < SYSLOGD_FILE_MAX;
}

int syslogd_parse_args(int argc, char **argv, syslogd_args_t *a)
{
    a->file    = SYSLOGD_DEFAULT_FILE;
    a->size_kb = SYSLOGD_DEFAULT_SIZE_KB;
    a->keep    = SYSLOGD_DEFAULT_KEEP;
    a->bad     = 0;

    for (int i = 1; i < argc; i++) {
        const char *o = argv[i];
        int bad = o[0] == '-' && o[1] && !o[2] ? o[1] : '-';
        if (bad == 'n') continue;
        const char *v = i + 1 < argc ? argv[i + 1] : "";
        char *end;
        long n = strtol(v, &end, 10);
        if (bad == 'O' && syslogd_file_ok(v)) a->file = v;
        else if (bad == 's' && !*end && n >= 1 && n <= SYSLOGD_MAX_SIZE_KB) a->size_kb = n;
        else if (bad == 'b' && !*end && *v && n >= 0 && n <= SYSLOGD_MAX_KEEP) a->keep = (int)n;
        else {
            a->bad = bad;
            return -EINVAL;
        }
        i++;
    }
    return 0;
}

/* The index of the NUL-separated word of `tab` equal to s[0..len), or -1. */
static int word_index(const char *tab, const char *s, size_t len)
{
    for (int i = 0; *tab; i++) {
        if (strncmp(tab, s, len) == 0 && !tab[len]) return i;
        while (*tab++) continue;
    }
    return -1;
}

int syslogd_conf_parse(char *text, syslogd_conf_t *c, char *msg, size_t msgcap)
{
    static const char FAC[] = "*\0kern\0user\0daemon\0";
    static const int8_t FAC_ID[] = { SYSLOGD_FAC_ANY, SYSLOGD_FAC_KERN, SYSLOGD_FAC_USER,
                                     SYSLOGD_FAC_DAEMON };
    static const char PRI[] = "*\0err\0warning\0info\0debug\0";
    static const int8_t PRI_LEVEL[] = { 7, 3, 4, 6, 7 };

    c->n = 0;
    for (int line_no = 1; *text; line_no++) {
        char *line = text + strspn(text, " \t\r");
        text += strcspn(text, "\n");
        if (*text) *text++ = '\0';
        if (*line == '\0' || *line == '#') continue;

        size_t sl = strcspn(line, " \t\r");
        char *file = line + sl + strspn(line + sl, " \t");
        size_t fl = strcspn(file, " \t\r");
        const char *rest = file + fl + strspn(file + fl, " \t\r");
        file[fl] = '\0';
        char *dot = line;
        while (dot < line + sl && *dot != '.') dot++;
        if (dot == line + sl) dot = NULL;
        int f = dot ? word_index(FAC, line, (size_t)(dot - line)) : -1;
        int l = dot ? word_index(PRI, dot + 1, sl - (size_t)(dot + 1 - line)) : -1;
        if (f < 0 || l < 0 || *rest || !syslogd_file_ok(file) || c->n >= SYSLOGD_MAX_RULES) {
            snprintf(msg, msgcap, "syslog.conf: line %d: expected 'facility.level /var/log/file' "
                     "(sizes: syslogd -s, -b)", line_no);
            return -EINVAL;
        }
        syslogd_rule_t *r = &c->rule[c->n++];
        r->facility = FAC_ID[f];
        r->max_level = PRI_LEVEL[l];
        snprintf(r->file, sizeof r->file, "/sd%s", file);
    }
    return 0;
}

void syslogd_conf_default(syslogd_conf_t *c, const char *file)
{
    c->n = 1;
    c->rule[0].facility  = SYSLOGD_FAC_ANY;
    c->rule[0].max_level = 7;
    snprintf(c->rule[0].file, sizeof c->rule[0].file, "/sd%s", file);
}

int syslogd_parse_kmsg(char *rec, size_t len, syslogd_rec_t *out)
{
    (void)len;
    char *end;
    unsigned long pri = strtoul(rec, &end, 10);
    char *semi = strchr(rec, ';');
    if (end == rec || *end != ',' || !semi) return -EINVAL;
    out->facility = (int)(pri >> 3);
    out->level    = (int)(pri & 7);

    out->text = semi + 1;
    out->tag = "kernel";
    char *nl = strchr(out->text, '\n');
    if (nl) {
        *nl++ = '\0';
        if (nl[0] == ' ' && nl[1] == 'T' && nl[2] == 'A' && nl[3] == 'G' && nl[4] == '=') {
            out->tag = nl + 5;
            nl = strchr(out->tag, '\n');
            if (nl) *nl = '\0';
            if (!*out->tag) out->tag = "kernel";
        }
    }
    return 0;
}
