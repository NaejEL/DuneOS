/*
 * shell_handoff.h — which typed lines the resident shells run themselves and
 * which they hand to /bin/sh whole (SCRIPT-04, ADR 067). Pure: no I/O, so
 * tests/host/test_shell_handoff.c compiles it.
 *
 * A line goes to `sh` when any statement of it needs the interpreter:
 *   - a keyword that opens or closes a block, or a function definition;
 *   - `$(`, outside single quotes, which covers `$((`;
 *   - an unquoted `(` or `)`;
 *   - a `&` that is not the trailing one of a simple command;
 *   - a command word naming a script (`*.sh`, with or without a `/`), or one of
 *     source . local shift return break continue jobs wait, or `run` of a script.
 * A word is only a keyword where a command starts, so `echo for done` stays.
 */
#ifndef SHELL_HANDOFF_H
#define SHELL_HANDOFF_H

#include <stddef.h>
#include <string.h>

#include "shell_config.h"

/* On a board without PSRAM the resident shell keeps the SCRIPT-01 interpreter, so
 * only what SCRIPT-04 added goes to `sh`: `( list )` where a command starts, `&`
 * that is not the trailing one of a simple command, `$!`, `jobs` and `wait`.
 * Blocks, functions, `$(...)`, `source` and scripts by name stay in the shell. */

#ifdef SHELL_THIN
static inline int shell_hand_delim(char c)
{
    return c == '\0' || c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == ';' ||
           c == '|' || c == '&' || c == '<' || c == '>' || c == '(' || c == ')';
}

/* The word [w, w+n), as typed, names a script: it ends in ".sh", any case. */
static inline int shell_hand_script(const char *w, size_t n)
{
    return n >= 3 && w[n - 3] == '.' && (w[n - 2] | 0x20) == 's' && (w[n - 1] | 0x20) == 'h';
}

/* The word is one that only `sh` runs where a command starts. */
static inline int shell_hand_word(const char *w, size_t n)
{
    static const char *const k[] = {
        "if", "then", "elif", "else", "fi", "for", "while", "do", "done", "case", "esac",
        "{", "}", "source", ".", "local", "shift", "return", "break", "continue", "jobs", "wait",
    };
    for (unsigned i = 0; i < sizeof(k) / sizeof(k[0]); i++)
        if (strlen(k[i]) == n && memcmp(w, k[i], n) == 0) return 1;
    return shell_hand_script(w, n);
}

static inline int shell_needs_sh(const char *line)
{
    const char *p = line;
    int cmd = 1;                 /* a command starts here */
    int run = 0;                 /* the word after `run` (and its `-b`) is the app */
    int amps = 0, before = 0, after = 0, op = 0;

    for (;;) {
        char c = *p;
        if (c == '\0' || c == '\n' || c == ';' || (c == '&' && p[1] == '&') ||
            (c == '|' && p[1] == '|')) {
            if (amps && !(amps == 1 && before && !after && !op)) return 1;
            amps = before = after = op = 0;
            cmd = 1;
            run = 0;
            if (c == '\0') return 0;
            p += (c == '&' || c == '|') ? 2 : 1;
            continue;
        }
        if (c == ' ' || c == '\t' || c == '\r') { p++; continue; }
        if (c == '\\' && p[1] == '\n') { p += 2; continue; }
        if (c == '#') { while (*p && *p != '\n') p++; continue; }
        if (c == '(' || c == ')') return 1;
        if (c == '&') { amps++; after = 0; cmd = 1; p++; continue; }
        if (c == '|') { op = 1; cmd = 1; p++; continue; }
        if (c == '<' || c == '>') {
            op = 1;
            while (*p == '<' || *p == '>') p++;
            while (*p == ' ' || *p == '\t') p++;
            while (!shell_hand_delim(*p)) p++;
            if (amps) after = 1; else before = 1;
            continue;
        }

        const char *w = p;
        while (!shell_hand_delim(*p)) {
            if (*p == '\'') {
                p++;
                while (*p && *p != '\'' && *p != '\n') p++;
                if (*p == '\'') p++;
            } else if (*p == '"') {
                for (p++; *p && *p != '"' && *p != '\n'; p++) {
                    if (*p == '\\' && p[1]) p++;
                    else if (*p == '$' && p[1] == '(') return 1;
                }
                if (*p == '"') p++;
            } else if (*p == '\\' && p[1]) {
                p += 2;
            } else if (*p == '$' && p[1] == '(') {
                return 1;
            } else {
                p++;
            }
        }
        size_t n = (size_t)(p - w);
        if (amps) after = 1; else before = 1;
        if (cmd && shell_hand_word(w, n)) return 1;
        if (run) {
            if (n == 2 && memcmp(w, "-b", 2) == 0) continue;
            if (shell_hand_script(w, n)) return 1;
            run = 0;
        } else if (cmd && n == 3 && memcmp(w, "run", 3) == 0) {
            run = 1;
        }
        cmd = 0;
    }
}
#else
/* The word at `p` is `k` (`jobs`, `wait`), alone. */
static inline int shell_hand_kw(const char *p, const char *k)
{
    while (*k) if (*p++ != *k++) return 0;
    return *p == '\0' || *p == ' ' || *p == '\t' || *p == '\n' || *p == ';' || *p == '&' || *p == '|';
}

/* The end of the `( ... )` that opens at `p` (its `)`, or the NUL). */
static inline const char *shell_hand_close(const char *p)
{
    for (int d = 0; *p; p++)
        if (*p == '(') d++;
        else if (*p == ')' && --d == 0) break;
    return p;
}

static __attribute__((noinline)) int shell_needs_sh(const char *p)
{
    int amp = 0, ops = 0, words = 0, pat = 0, start = 1;
    char last = 0, prev = ' ', q = 0;      /* last: the last thing in the statement */
    const char *w = p;
    for (;; prev = *p++) {
        char c = *p;
        if (q) {
            if (c == q) q = 0;
            else if (!c) return 0;
            else if (q == '"' && c == '$' && p[1] == '!') return 1;
            continue;
        }
        if (c == ' ' || c == '\t' || c == '\r') continue;
        if (c == '#' && (prev == ' ' || prev == '\t' || prev == '\n')) {
            while (p[1] && p[1] != '\n') p++;
            continue;
        }
        if (c == ';' || c == '\n' || !c || (c == '&' && p[1] == '&') || (c == '|' && p[1] == '|')) {
            if (amp && !(amp == 1 && last == '&' && !ops && words)) return 1;
            if (!c) return 0;
            pat = c == ';' && p[1] == ';';
            if (pat || c == '&' || c == '|') p++;
            amp = ops = words = 0;
            last = 0;
            start = 1;
            continue;
        }
        if (start) {
            start = 0;
            if (shell_hand_kw(p, "jobs") || shell_hand_kw(p, "wait")) return 1;
        }
        if (c == '&') { amp++; last = '&'; continue; }
        if (c == '|' || c == '<' || c == '>') { ops = 1; last = c; continue; }
        if (c == '$' && p[1] == '!') return 1;
        if (c == '(') {
            const char *e = p + 1;
            while (*e == ' ' || *e == '\t') e++;
            if (*e == ')') p = e;
            else if (!pat && prev != '$') return 1;
            else p = shell_hand_close(p);
            if (!*p) return 0;
            pat = 0;
        } else if (c == '\\' && p[1]) {
            p++;
        } else {
            if (c == '\'' || c == '"') q = c;
            if (prev == ' ' || prev == '\t' || prev == '\n' || prev == ';' || prev == '&' || prev == '|') w = p;
            pat = c == 'n' && p == w + 1 && w[0] == 'i' && (p[1] == ' ' || p[1] == '\t');
        }
        words = 1;
        last = 'x';
    }
}
#endif

#endif
