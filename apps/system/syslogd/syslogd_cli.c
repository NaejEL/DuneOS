#include "syslogd_cli.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int parse_uint(const char *s, long max, long *out)
{
    if (!*s) return -1;
    long v = 0;
    for (; *s; s++) {
        if (*s < '0' || *s > '9') return -1;
        v = v * 10 + (*s - '0');
        if (v > max) return -1;
    }
    *out = v;
    return 0;
}

int syslogd_parse_args(int argc, char **argv, syslogd_args_t *a)
{
    memset(a, 0, sizeof *a);
    snprintf(a->file, sizeof a->file, "%s", SYSLOGD_DEFAULT_FILE);
    a->size_kb = SYSLOGD_DEFAULT_SIZE_KB;
    a->keep    = SYSLOGD_DEFAULT_KEEP;

    for (int i = 1; i < argc; i++) {
        const char *o = argv[i];
        if (o[0] != '-' || o[1] == '\0' || o[2] != '\0') {
            a->bad = o[0] == '-' && o[1] ? o[1] : '-';
            return -EINVAL;
        }
        if (o[1] == 'n') continue;
        if (o[1] != 'O' && o[1] != 's' && o[1] != 'b') {
            a->bad = o[1];
            return -EINVAL;
        }
        if (i + 1 >= argc) {
            a->bad = '-';
            return -EINVAL;
        }
        const char *v = argv[++i];
        long n;
        if (o[1] == 'O') {
            if (strlen(v) >= sizeof a->file) { a->bad = 'O'; return -EINVAL; }
            snprintf(a->file, sizeof a->file, "%s", v);
        } else if (o[1] == 's') {
            if (parse_uint(v, SYSLOGD_MAX_SIZE_KB, &n) != 0 || n < 1) { a->bad = 's'; return -EINVAL; }
            a->size_kb = n;
        } else {
            if (parse_uint(v, SYSLOGD_MAX_KEEP, &n) != 0) { a->bad = 'b'; return -EINVAL; }
            a->keep = (int)n;
        }
    }
    return 0;
}

static int fail(char *msg, size_t cap, int line, const char *what, const char *word)
{
    if (word)
        snprintf(msg, cap, "syslog.conf: line %d: %s '%s'", line, what, word);
    else
        snprintf(msg, cap, "syslog.conf: line %d: %s", line, what);
    return -EINVAL;
}

static int parse_selector(const char *sel, syslogd_rule_t *r)
{
    const char *dot = strchr(sel, '.');
    if (!dot || dot == sel || dot[1] == '\0') return -1;
    size_t fl = (size_t)(dot - sel);
    const char *pri = dot + 1;

    if (fl == 1 && sel[0] == '*') r->facility = SYSLOGD_FAC_ANY;
    else if (fl == 4 && strncmp(sel, "kern", 4) == 0) r->facility = SYSLOGD_FAC_KERN;
    else if (fl == 4 && strncmp(sel, "user", 4) == 0) r->facility = SYSLOGD_FAC_USER;
    else if (fl == 6 && strncmp(sel, "daemon", 6) == 0) r->facility = SYSLOGD_FAC_DAEMON;
    else return -1;

    if (strcmp(pri, "*") == 0) r->max_level = 7;
    else if (strcmp(pri, "err") == 0) r->max_level = 3;
    else if (strcmp(pri, "warning") == 0) r->max_level = 4;
    else if (strcmp(pri, "info") == 0) r->max_level = 6;
    else if (strcmp(pri, "debug") == 0) r->max_level = 7;
    else return -1;
    return 0;
}

static int is_old_yaml_key(const char *w)
{
    return strncmp(w, "file_cap_kb", 11) == 0 || strncmp(w, "dir_cap_kb", 10) == 0 ||
           strncmp(w, "interval_s", 10) == 0;
}

int syslogd_conf_parse(const char *text, syslogd_conf_t *c, char *msg, size_t msgcap)
{
    c->n = 0;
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
        while (n > 0 && (line[n - 1] == '\r' || line[n - 1] == ' ' || line[n - 1] == '\t')) n--;
        line[n] = '\0';

        const char *s = line;
        while (*s == ' ' || *s == '\t') s++;
        if (*s == '\0' || *s == '#') continue;
        if (too_long) return fail(msg, msgcap, line_no, "line too long", NULL);

        if (is_old_yaml_key(s)) {
            snprintf(msg, msgcap,
                     "syslog.conf: line %d: the old logd YAML keys are gone; use syslogd -s SIZE (KiB) and -b N",
                     line_no);
            return -EINVAL;
        }

        char sel[32], file[SYSLOGD_FILE_MAX + 8];
        const char *q = s;
        size_t sl = 0;
        while (*q && *q != ' ' && *q != '\t') {
            if (sl + 1 < sizeof sel) sel[sl++] = *q;
            q++;
        }
        sel[sl] = '\0';
        while (*q == ' ' || *q == '\t') q++;
        size_t fl = strlen(q);
        if (fl == 0) return fail(msg, msgcap, line_no, "no file for selector", sel);
        if (fl >= sizeof file) return fail(msg, msgcap, line_no, "file name too long", NULL);
        memcpy(file, q, fl + 1);

        if (strchr(file, ' ') || strchr(file, '\t'))
            return fail(msg, msgcap, line_no, "more than one action on", sel);
        if (strchr(sel, ';') || strchr(sel, ',') || strchr(sel, '!') || strchr(sel, '='))
            return fail(msg, msgcap, line_no, "unsupported selector", sel);

        if (c->n >= SYSLOGD_MAX_RULES) return fail(msg, msgcap, line_no, "too many rules", NULL);
        syslogd_rule_t *r = &c->rule[c->n];
        if (parse_selector(sel, r) != 0) return fail(msg, msgcap, line_no, "unsupported selector", sel);

        if (file[0] != '/') return fail(msg, msgcap, line_no, "unsupported action", file[0] == '@' ? "@host" : "?");
        if (strncmp(file, "/var/log/", 9) != 0 || strlen(file) >= SYSLOGD_FILE_MAX ||
            strchr(file + 9, '/') || file[9] == '\0' || file[9] == '.')
            return fail(msg, msgcap, line_no, "the file must be directly under /var/log:", file);
        memcpy(r->file, file, strlen(file) + 1);
        c->n++;
    }
    return 0;
}

void syslogd_conf_default(syslogd_conf_t *c, const char *file)
{
    memset(c, 0, sizeof *c);
    c->n = 1;
    c->rule[0].facility  = SYSLOGD_FAC_ANY;
    c->rule[0].max_level = 7;
    snprintf(c->rule[0].file, sizeof c->rule[0].file, "%s", file);
}

int syslogd_rule_matches(const syslogd_rule_t *r, int facility, int level)
{
    if (r->facility != SYSLOGD_FAC_ANY && r->facility != facility) return 0;
    return level <= r->max_level;
}

int syslogd_resolve(const char *root, const char *name, char *out, size_t cap)
{
    if (strncmp(name, "/var/log/", 9) != 0 || name[9] == '\0' || strchr(name + 9, '/'))
        return -EINVAL;
    int n = snprintf(out, cap, "%s/%s", root, name + 9);
    return n > 0 && (size_t)n < cap ? 0 : -EINVAL;
}

int syslogd_parse_kmsg(const char *rec, size_t len, syslogd_rec_t *out)
{
    memset(out, 0, sizeof *out);
    snprintf(out->tag, sizeof out->tag, "kernel");

    char head[64];
    const char *semi = memchr(rec, ';', len < sizeof head ? len : sizeof head - 1);
    if (!semi) return -EINVAL;
    size_t hl = (size_t)(semi - rec);
    memcpy(head, rec, hl);
    head[hl] = '\0';

    char *end;
    unsigned long pri = strtoul(head, &end, 10);
    if (end == head || *end != ',') return -EINVAL;
    out->facility = (int)(pri >> 3);
    out->level    = (int)(pri & 7);
    char *seq_end = strchr(end + 1, ',');
    if (!seq_end) return -EINVAL;
    for (const char *d = seq_end + 1; *d >= '0' && *d <= '9'; d++)
        out->ts_us = out->ts_us * 10u + (uint64_t)(*d - '0');

    const char *t = semi + 1;
    const char *stop = rec + len;
    size_t tl = 0;
    while (t + tl < stop && t[tl] != '\n') tl++;
    if (tl >= sizeof out->text) tl = sizeof out->text - 1;
    memcpy(out->text, t, tl);
    out->text[tl] = '\0';

    const char *next = t + tl;
    while (next < stop && *next != '\n') next++;
    if (next < stop) next++;
    if (stop - next > 5 && strncmp(next, " TAG=", 5) == 0) {
        size_t k = 0;
        for (const char *g = next + 5; g < stop && *g != '\n' && k + 1 < sizeof out->tag; g++)
            out->tag[k++] = *g;
        if (k) out->tag[k] = '\0';
    }
    return 0;
}

int syslogd_needs_rotation(long bytes, long size_kb)
{
    return bytes >= size_kb * 1024L;
}

int syslogd_rotate(const char *path, int keep, const syslogd_fsops_t *ops)
{
    char from[112], to[112];
    if (keep <= 0) return ops->unlink_fn(path, ops->ctx);

    snprintf(to, sizeof to, "%s.%d", path, keep - 1);
    ops->unlink_fn(to, ops->ctx);
    for (int i = keep - 1; i > 0; i--) {
        snprintf(from, sizeof from, "%s.%d", path, i - 1);
        snprintf(to, sizeof to, "%s.%d", path, i);
        ops->rename_fn(from, to, ops->ctx);
    }
    snprintf(to, sizeof to, "%s.0", path);
    return ops->rename_fn(path, to, ops->ctx);
}

int syslogd_is_rotated(const char *name)
{
    size_t n = strlen(name);
    size_t i = n;
    while (i > 0 && name[i - 1] >= '0' && name[i - 1] <= '9') i--;
    return i > 0 && i < n && name[i - 1] == '.';
}
