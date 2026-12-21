/*
 * shell_complete.h — is the text typed so far a whole command? (SCRIPT-01, ADR 037
 * addendum). The pure side of line continuation, multi-line entry and the check
 * run before a script: no I/O, so tests/host/test_shell_complete.c compiles it.
 *
 * It reads the text the way the interpreter's statement splitter does: `;` and a
 * newline end a statement, a quote does not cross a newline, and `#` starts a
 * comment only where a statement starts.
 */
#ifndef SHELL_COMPLETE_H
#define SHELL_COMPLETE_H

#include <stddef.h>
#include <string.h>

#define SHELL_PROMPT2          "> "   /* shown while a block is unfinished */
#define SHELL_BLOCK_DEPTH_MAX  3
#define SHELL_STMT_MAX         255    /* a statement longer than this is not run */

typedef enum {
    SHELL_INPUT_COMPLETE,
    SHELL_INPUT_MORE,      /* a block or a trailing backslash is still open */
    SHELL_INPUT_ERROR,     /* a closer with nothing to close */
} shell_input_t;

static inline int shell_blank(char c) { return c == ' ' || c == '\t'; }

static inline int is_name_char(char c)
{
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
           (c >= '0' && c <= '9') || c == '_';
}

/* If `s` begins with the word `k`, the text after it (past blanks), else NULL. */
static inline const char *shell_kw(const char *s, const char *k)
{
    size_t l = strlen(k);
    if (strncmp(s, k, l) == 0 && (s[l] == '\0' || shell_blank(s[l]))) {
        const char *r = s + l;
        while (shell_blank(*r)) r++;
        return r;
    }
    return NULL;
}

/* `NAME()`, blanks allowed inside and after, then nothing or `{`: 1 with the
 * name length and the text from there (`end` when nothing follows). `end` bounds
 * the statement; NULL means up to the NUL. */
static inline int shell_funcdef(const char *s, const char *end, int *nlen, const char **rest)
{
    if (!end) end = s + strlen(s);
    const char *p = s;
    while (p < end && is_name_char(*p)) p++;
    if (p == s || (*s >= '0' && *s <= '9')) return 0;
    *nlen = (int)(p - s);
    for (const char *c = "()"; *c; c++) {
        while (p < end && shell_blank(*p)) p++;
        if (p >= end || *p++ != *c) return 0;
    }
    while (p < end && shell_blank(*p)) p++;
    if (p < end && *p != '{') return 0;
    *rest = p;
    return 1;
}

/* The first unquoted ')' of [s, end), or NULL. `end` NULL: up to the NUL. */
static inline const char *shell_close_paren(const char *s, const char *end)
{
    if (!end) end = s + strlen(s);
    for (; s < end; s++) {
        if (*s == '\'' || *s == '"') { char q = *s++; while (s < end && *s != q) s++; }
        else if (*s == ')') return s;
    }
    return NULL;
}

#ifdef SHELL_SH
/* The text past the ')' that closes the '(' at `p`, or NULL when the text ends
 * first (`end` NULL: up to the NUL). Quotes and comment lines are skipped, and so
 * is the ')' that ends a case pattern, so a case inside a group does not close it.
 * Only `sh` calls it: a resident shell hands a `(` over before any of this runs. */
static __attribute__((noinline, unused)) const char *shell_paren_end(const char *p, const char *end)
{
    int depth = 0, casing = 0, pat = 0, wstart = 1;
    if (!end) end = p + strlen(p);
    for (; p < end; p++) {
        char c = *p;
        if (c == '\'' || c == '"') {
            for (p++; p < end && *p != c && *p != '\n'; p++) ;
            wstart = 0;
            continue;
        }
        if (c == '\\') { p++; wstart = 0; continue; }
        if (c == '#' && wstart) { while (p < end && *p != '\n') p++; continue; }
        if (wstart && p[0] == 'c' && end - p > 4 && memcmp(p, "case", 4) == 0 && shell_blank(p[4])) { casing++; pat = 2; }
        else if (wstart && pat == 2 && p[0] == 'i' && p + 2 < end && p[1] == 'n' && shell_blank(p[2])) pat = 1;
        else if (wstart && casing && p[0] == 'e' && memcmp(p, "esac", 4) == 0) { casing--; pat = 0; }
        wstart = shell_blank(c) || c == '\n' || c == ';' || c == '(' || c == ')' || c == '|' || c == '&';
        if (c == ';' && p + 1 < end && p[1] == ';' && casing) { pat = 1; p++; continue; }
        if (c == '(' && pat != 1) depth++;
        else if (c == ')') {
            if (pat == 1) pat = 0;
            else if (--depth == 0) return p + 1;
        }
    }
    return NULL;
}
#endif

/* After `case WORD in`: the text past the `in` of the header at `q`, or NULL. */
static inline const char *shell_case_in(const char *q, const char *end)
{
    if (!end) end = q + strlen(q);
    q += 4;
    while (q < end && shell_blank(*q)) q++;
    while (q < end && !shell_blank(*q)) {
        if (*q == '\'' || *q == '"') { char c = *q++; while (q < end && *q != c) q++; }
        if (q < end) q++;
    }
    while (q < end && shell_blank(*q)) q++;
    if (end - q < 2 || q[0] != 'i' || q[1] != 'n' || (end - q > 2 && !shell_blank(q[2]))) return NULL;
    return q + 2;
}

/* The word at `q` when it is one the block structure reads (`*len` its length):
 *   i if   l for/while   c case   I fi   L done   C esac   F }   t then/do/else   { {
 * else 0. `end` NULL: up to the NUL. */
static inline int shell_word_kind(const char *q, const char *end, int *len)
{
    static const struct { char w[6]; char k; } t[] = {
        { "if", 'i' }, { "for", 'l' }, { "while", 'l' }, { "case", 'c' }, { "fi", 'I' },
        { "done", 'L' }, { "esac", 'C' }, { "}", 'F' }, { "then", 't' }, { "do", 't' },
        { "else", 't' }, { "{", '{' },
    };
    if (!end) end = q + strlen(q);
    *len = 0;
    for (unsigned i = 0; i < sizeof(t) / sizeof(t[0]); i++) {
        int l = (int)strlen(t[i].w);
        if (end - q >= l && memcmp(q, t[i].w, (size_t)l) == 0 &&
            (q + l == end || shell_blank(q[l]) || q[l] == '\\')) {
            *len = l;
            return t[i].k;
        }
    }
    return 0;
}

/* A backslash that ends a line, with the newline after it. */
static inline int shell_cont_len(const char *p)
{
    if (p[0] != '\\') return 0;
    if (p[1] == '\n') return 2;
    if (p[1] == '\r' && p[2] == '\n') return 3;
    return 0;
}

/* Removes every backslash-newline (also with a CR) outside single quotes and
 * outside a comment line, in place. The new length, or -1 when a statement that
 * took a join is longer than SHELL_STMT_MAX. */
static inline int shell_join_lines(char *s)
{
    char *w = s;
    int   start = 1, comment = 0, dq = 0, joined = 0, len = 0;
    for (const char *r = s; *r; ) {
        char c = *r;
        int  k = comment ? 0 : shell_cont_len(r);
        if (k) { r += k; joined = 1; continue; }
        if (!comment && c == '\'' && !dq) {
            *w++ = *r++; len++;
            while (*r && *r != '\'' && *r != '\n') { *w++ = *r++; len++; }
            if (*r == '\'') { *w++ = *r++; len++; }
            start = 0;
            continue;
        }
        if (c == '\n' || (!dq && !comment && c == ';')) {
            if (joined && len > SHELL_STMT_MAX) return -1;
            start = 1; comment = 0; joined = 0; len = 0; dq = 0;
        } else {
            if (c == '"') dq ^= 1;
            if (start && c == '#') comment = 1;
            if (!shell_blank(c)) start = 0;
            len++;
        }
        *w++ = *r++;
    }
    if (joined && len > SHELL_STMT_MAX) return -1;
    *w = '\0';
    return (int)(w - s);
}

#define SHELL_ST_STMT   1   /* a statement [s, e) */
#define SHELL_ST_DSEMI  2   /* a `;;` follows it (alone when SHELL_ST_STMT is not set) */
#define SHELL_ST_CONT   4   /* it ends in a backslash with nothing after it */

#ifdef SHELL_OLD
/* The next statement of the text at `*pp`, the way the interpreter splits it:
 * blanks, newlines and `;` between statements, a `#` line skipped, a quote that
 * does not cross a newline, a trailing blank cut off. 0 at the end of the text. */
static inline int shell_stmt_next(const char **pp, const char **s, const char **e)
{
    const char *p = *pp;
    for (;;) {
        int k;
        while ((k = shell_cont_len(p)) != 0 || shell_blank(*p) || *p == '\n' || *p == '\r' || *p == ';') {
            if (*p == ';' && p[1] == ';') { *pp = p + 2; return SHELL_ST_DSEMI; }
            p += k ? k : 1;
        }
        if (*p != '#') break;
        while (*p && *p != '\n') p++;
    }
    *pp = p;
    if (!*p) return 0;
    *s = p;
    int flags = SHELL_ST_STMT;
    while (*p && *p != ';' && *p != '\n') {
        if (*p == '\'' || *p == '"') {
            char c = *p++;
            while (*p && *p != c && *p != '\n') p++;
            if (*p == c) p++;
        } else if (*p == '\\') {
            int k = shell_cont_len(p);
            if (k) { p += k; continue; }
            if (!p[1] || (p[1] == '\r' && !p[2])) { flags |= SHELL_ST_CONT; p++; break; }
            p += 2;
        } else {
            p++;
        }
    }
    const char *q = p;
    while (q > *s && (shell_blank(q[-1]) || q[-1] == '\r')) q--;
    *e = q;
    if (p[0] == ';' && p[1] == ';') { flags |= SHELL_ST_DSEMI; p += 2; }
    else if (*p) p++;
    *pp = p;
    return flags;
}
#else
/* The next statement of the text at `*pp` (up to `end`, NULL: the NUL), the way
 * the interpreter splits it: blanks, newlines and `;` between statements, a `#`
 * line skipped, a quote that does not cross a newline, a `( ... )` group kept
 * whole (a subshell, `$(...)`), a lone `&` ending the statement it follows
 * (kept in it; `a&b` is one statement), a trailing blank cut off. 0 at the end of the text. */
static inline int shell_stmt_next_to(const char **pp, const char *end, const char **s, const char **e)
{
    const char *p = *pp;
    if (!end) end = p + strlen(p);
    for (;;) {
        int k;
        while (p < end && ((k = shell_cont_len(p)) != 0 || shell_blank(*p) || *p == '\n' || *p == '\r' || *p == ';')) {
            if (*p == ';' && p + 1 < end && p[1] == ';') { *pp = p + 2; return SHELL_ST_DSEMI; }
            p += k ? k : 1;
        }
        if (p >= end || *p != '#') break;
        while (p < end && *p != '\n') p++;
    }
    *pp = p;
    if (p >= end) return 0;
    *s = p;
    int flags = SHELL_ST_STMT, amp = 0;
    while (p < end && *p != ';' && *p != '\n') {
        if (*p == '\'' || *p == '"') {
            char c = *p++;
            while (p < end && *p != c && *p != '\n') p++;
            if (p < end && *p == c) p++;
        } else if (*p == '\\') {
            int k = shell_cont_len(p);
            if (k) { p += k; continue; }
            if (p + 1 >= end || (p[1] == '\r' && p + 2 >= end)) { flags |= SHELL_ST_CONT; p++; break; }
            p += 2;
#ifdef SHELL_SH
        } else if (*p == '(') {
            const char *c = shell_paren_end(p, end);
            p = c ? c : p + 1;
        } else if (*p == '&') {
            if (p + 1 < end && p[1] == '&') { p += 2; continue; }
            int ends = p + 1 >= end || shell_blank(p[1]) || p[1] == '\n' || p[1] == '\r' || p[1] == ';';
            p++;
            if (ends) { amp = 1; break; }
#endif
        } else {
            p++;
        }
    }
    const char *q = p;
    while (q > *s && (shell_blank(q[-1]) || q[-1] == '\r')) q--;
    *e = q;
    if (amp) { *pp = p + (p < end); return flags; }   /* past the blank after `&`, which the caller may overwrite */
    if (p + 1 < end && p[0] == ';' && p[1] == ';') { flags |= SHELL_ST_DSEMI; p += 2; }
    else if (p < end) p++;
    *pp = p;
    return flags;
}

static inline int shell_stmt_next(const char **pp, const char **s, const char **e)
{
    return shell_stmt_next_to(pp, NULL, s, e);
}
#endif

/* The closer a block of kind `k` still waits for. */
#define SHELL_CLOSER(k) ((k) == 'I' ? "fi" : (k) == 'L' ? "done" : (k) == 'F' ? "}" : "esac")

#ifdef SHELL_OLD
/* Block kinds on the stack are the kind of their closer (I fi, L done, F }), and
 * for a case c while it waits for an item, C inside one. */
static inline shell_input_t shell_input_check(const char *t, const char **missing)
{
    char st[SHELL_BLOCK_DEPTH_MAX];
    int  sp = 0, brace_wait = 0, cont = 0, f;
    const char *p = t, *q, *e;
    if (missing) *missing = NULL;

    while ((f = shell_stmt_next(&p, &q, &e)) != 0) {
        int want_brace = brace_wait;
        brace_wait = 0;
        cont = f & SHELL_ST_CONT;
        while ((f & SHELL_ST_STMT) != 0) {
            int k;
            while ((k = shell_cont_len(q)) != 0 || shell_blank(*q)) q += k ? k : 1;
            if (q >= e) break;

            int  wl = 0;
            int  wk = shell_word_kind(q, e, &wl);
            char push = 0;

            if (sp && st[sp - 1] == 'c' && wk != 'C') {
                const char *r = shell_close_paren(q, e);
                if (!r) return SHELL_INPUT_ERROR;
                st[sp - 1] = 'C';
                q = r + 1;
                continue;
            }
            if (want_brace) {
                if (wk != '{') return SHELL_INPUT_ERROR;
                want_brace = 0;
                push = 'F';
            } else if (wk == 'i' || wk == 'l' || wk == 'c') {
                push = wk == 'i' ? 'I' : wk == 'l' ? 'L' : 'c';
            } else if (wk == 'I' || wk == 'L' || wk == 'C' || wk == 'F') {
                if (!sp || (st[sp - 1] != wk && !(wk == 'C' && st[sp - 1] == 'c'))) return SHELL_INPUT_ERROR;
                sp--;
                break;
            } else if (wk == 't') {
                q += wl;
                continue;
            } else if (wk == '{') {
                return SHELL_INPUT_ERROR;
            } else {
                int nl;
                const char *rest;
                if (!shell_funcdef(q, e, &nl, &rest)) break;
                if (rest >= e) { brace_wait = 1; break; }
                push = 'F';
                wl = (int)(rest - q);
                wk = 'f';
            }
            if (sp >= SHELL_BLOCK_DEPTH_MAX) return SHELL_INPUT_ERROR;
            st[sp++] = push;
            if (push == 'c') {
                if (!(q = shell_case_in(q, e))) return SHELL_INPUT_ERROR;
            } else if (push == 'F') {
                q += wl + (wk == 'f');
            } else {
                break;
            }
        }
        if (want_brace) return SHELL_INPUT_ERROR;
        if (f & SHELL_ST_DSEMI) {
            if (!sp || (st[sp - 1] != 'c' && st[sp - 1] != 'C')) return SHELL_INPUT_ERROR;
            st[sp - 1] = 'c';
        }
    }

    if (cont) return SHELL_INPUT_MORE;
    if (brace_wait) { if (missing) *missing = "}"; return SHELL_INPUT_MORE; }
    if (sp) {
        if (missing) *missing = SHELL_CLOSER(st[sp - 1]);
        return SHELL_INPUT_MORE;
    }
    return SHELL_INPUT_COMPLETE;
}
#else
/* Block kinds on the stack are the kind of their closer (I fi, L done, F }), and
 * for a case c while it waits for an item, C inside one. A `( ... )` is one more
 * level of the same depth budget: its text is checked as a whole of its own, `lvl`
 * levels down. The text is [t, end), `end` NULL meaning up to the NUL. */
static inline shell_input_t shell_input_range(const char *t, const char *end, int lvl,
                                              const char **missing)
{
    char st[SHELL_BLOCK_DEPTH_MAX];
    int  sp = 0, brace_wait = 0, cont = 0, f;
    const char *p = t, *q, *e;
    if (missing) *missing = NULL;
    if (!end) end = t + strlen(t);

    while ((f = shell_stmt_next_to(&p, end, &q, &e)) != 0) {
        int want_brace = brace_wait;
        brace_wait = 0;
        cont = f & SHELL_ST_CONT;
        while ((f & SHELL_ST_STMT) != 0) {
            int k;
            while ((k = shell_cont_len(q)) != 0 || shell_blank(*q)) q += k ? k : 1;
            if (q >= e) break;

            int  wl = 0;
            int  wk = shell_word_kind(q, e, &wl);
            char push = 0;

            if (sp && st[sp - 1] == 'c' && wk != 'C') {
                const char *r = shell_close_paren(q, e);
                if (!r) return SHELL_INPUT_ERROR;
                st[sp - 1] = 'C';
                q = r + 1;
                continue;
            }
            if (want_brace) {
                if (wk != '{') return SHELL_INPUT_ERROR;
                want_brace = 0;
                push = 'F';
#ifdef SHELL_SH
            } else if (*q == '(') {
                const char *close = shell_paren_end(q, end);
                if (!close) { if (missing) *missing = ")"; return SHELL_INPUT_MORE; }
                if (lvl + sp >= SHELL_BLOCK_DEPTH_MAX ||
                    shell_input_range(q + 1, close - 1, lvl + sp + 1, NULL) != SHELL_INPUT_COMPLETE)
                    return SHELL_INPUT_ERROR;
                q = close;
                while (q < e && shell_blank(*q)) q++;
                if (q + 1 < e && (q[0] == '&' || q[0] == '|') && q[1] == q[0]) { q += 2; continue; }
                break;
#endif
            } else if (wk == 'i' || wk == 'l' || wk == 'c') {
                push = wk == 'i' ? 'I' : wk == 'l' ? 'L' : 'c';
            } else if (wk == 'I' || wk == 'L' || wk == 'C' || wk == 'F') {
                if (!sp || (st[sp - 1] != wk && !(wk == 'C' && st[sp - 1] == 'c'))) return SHELL_INPUT_ERROR;
                sp--;
                break;
            } else if (wk == 't') {
                q += wl;
                continue;
            } else if (wk == '{') {
                return SHELL_INPUT_ERROR;
            } else {
                int nl;
                const char *rest;
                if (!shell_funcdef(q, e, &nl, &rest)) break;
                if (rest >= e) { brace_wait = 1; break; }
                push = 'F';
                wl = (int)(rest - q);
                wk = 'f';
            }
            if (lvl + sp >= SHELL_BLOCK_DEPTH_MAX) return SHELL_INPUT_ERROR;
            st[sp++] = push;
            if (push == 'c') {
                if (!(q = shell_case_in(q, e))) return SHELL_INPUT_ERROR;
            } else if (push == 'F') {
                q += wl + (wk == 'f');
            } else {
                break;
            }
        }
        if (want_brace) return SHELL_INPUT_ERROR;
        if (f & SHELL_ST_DSEMI) {
            if (!sp || (st[sp - 1] != 'c' && st[sp - 1] != 'C')) return SHELL_INPUT_ERROR;
            st[sp - 1] = 'c';
        }
    }

    if (cont) return SHELL_INPUT_MORE;
    if (brace_wait) { if (missing) *missing = "}"; return SHELL_INPUT_MORE; }
    if (sp) {
        if (missing) *missing = SHELL_CLOSER(st[sp - 1]);
        return SHELL_INPUT_MORE;
    }
    return SHELL_INPUT_COMPLETE;
}

static inline shell_input_t shell_input_check(const char *t, const char **missing)
{
    return shell_input_range(t, NULL, 0, missing);
}
#endif

/* Appends `line` to the pending block `blk` (`len` bytes, room for `cap`, NUL
 * included) after a newline. The new length, or -1 when it does not fit. */
static inline int shell_block_add(char *blk, int len, int cap, const char *line)
{
    int n = (int)strlen(line);
    if (len + (len > 0) + n + 1 > cap) return -1;
    if (len > 0) blk[len++] = '\n';
    memcpy(blk + len, line, (size_t)n + 1);
    return len + n;
}

#endif
