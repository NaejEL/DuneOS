/*
 * shell_bg.h — whether a statement ends in a background `&` (SHELL-BG-01, SCRIPT-04,
 * SHELL-RUN-01).
 *
 * Pure: shell_cmds.c includes this header and tests/host/test_shell_bg.c drives
 * it directly.
 */
#ifndef SHELL_BG_H
#define SHELL_BG_H

#include <stddef.h>
#include <string.h>

#include "shell_wait.h"

typedef enum {
    SHELL_AMP_NONE,       /* no background marker: run as usual */
    SHELL_AMP_TRAILING,   /* the statement ends in `&`: *cut is that `&` */
    SHELL_AMP_REFUSED,    /* a `&` with no command before it, or text after it, or a pipe */
} shell_amp_t;

/* Scans one statement (the splitter has already cut a list at its `&`s). `&&`
 * and `||` are operators, not markers; a quoted, backslashed or parenthesised
 * `&` is literal. Only a lone `&` that is the last token counts. Redirections
 * (`<`, `>`, `>>`, `2>`, `2>&1`) are part of the command it backgrounds; outside
 * `sh` a pipe is refused. Whether the command before it can run in the background
 * is for the caller. `*list`, when given, is set when the text holds a top-level
 * `&&` or `||`: a `&` after those backgrounds more than its own statement. */
static inline shell_amp_t shell_amp_scan(const char *s, size_t *cut, int *list)
{
    int    lone = 0, lst = 0;
#ifndef SHELL_SH
    int    pipe = 0;
#endif
    size_t amp = 0;

    for (size_t i = 0; s[i]; i++) {
        char c = s[i];
        if (c == '\'' || c == '"') {
            while (s[++i] && s[i] != c) {}
            if (!s[i]) break;
        } else if (c == '\\' && s[i + 1]) {
            i++;
#ifdef SHELL_SH
        } else if (c == '(') {
            const char *e = shell_paren_end(s + i, NULL);
            if (e) i = (size_t)(e - s) - 1;
#endif
        } else if ((c == '&' || c == '|') && s[i + 1] == c) {
            lst = 1;
            i++;
        } else if (c == '&' && (i == 0 || s[i - 1] != '>')) {
            lone++;
            amp = i;
#ifndef SHELL_SH
        } else if (c == '|') {
            pipe = 1;
#endif
        }
    }
    if (list) *list = lst;
    if (!lone) return SHELL_AMP_NONE;
#ifdef SHELL_SH
    if (lone > 1) return SHELL_AMP_REFUSED;
#else
    if (lone > 1 || pipe) return SHELL_AMP_REFUSED;
#endif

    for (size_t j = amp + 1; s[j]; j++)
        if (s[j] != ' ' && s[j] != '\t') return SHELL_AMP_REFUSED;
    size_t k = 0;
    while (k < amp && (s[k] == ' ' || s[k] == '\t')) k++;
    if (k == amp) return SHELL_AMP_REFUSED;
    *cut = amp;
    return SHELL_AMP_TRAILING;
}

#endif
