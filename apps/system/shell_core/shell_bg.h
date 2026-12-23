/*
 * shell_bg.h — how `run` splits its options, and whether a statement ends in a
 * background `&` (SHELL-BG-01, SCRIPT-04).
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
    SHELL_RUN_FG,      /* run <app> [args] */
    SHELL_RUN_BG,      /* run -b <app> [args] */
    SHELL_RUN_USAGE,   /* no app named */
} shell_run_mode_t;

typedef struct {
    shell_run_mode_t mode;
    int              app;   /* index in argv of the app name (FG/BG only) */
} shell_run_req_t;

static inline shell_run_req_t shell_run_parse(int argc, char **argv)
{
    shell_run_req_t r = { SHELL_RUN_USAGE, 0 };
    if (argc >= 2 && strcmp(argv[1], "-b") == 0) {
        if (argc >= 3) { r.mode = SHELL_RUN_BG; r.app = 2; }
    } else if (argc >= 2) {
        r.mode = SHELL_RUN_FG; r.app = 1;
    }
    return r;
}

typedef enum {
    SHELL_AMP_NONE,       /* no background marker: run as usual */
    SHELL_AMP_TRAILING,   /* the statement ends in `&`: *cut is that `&` */
    SHELL_AMP_REFUSED,    /* a `&` with no command before it, or text after it */
} shell_amp_t;

/* Scans one statement (the splitter has already cut a list at its `&`s). `&&`
 * and `||` are operators, not markers; a quoted, backslashed or parenthesised
 * `&` is literal. Only a lone `&` that is the last token counts. Whether the
 * command before it can run in the background is for shell_stream_ok. */
static inline shell_amp_t shell_amp_scan(const char *s, size_t *cut)
{
    int    lone = 0;
#ifndef SHELL_SH
    int    op = 0;
#endif
    size_t amp = 0;

    for (size_t i = 0; s[i]; i++) {
        char c = s[i];
        if (c == '\'' || c == '"') {
            i++;
            while (s[i] && s[i] != c) i++;
            if (!s[i]) break;
        } else if (c == '\\' && s[i + 1]) {
            i++;
#ifdef SHELL_SH
        } else if (c == '(') {
            const char *e = shell_paren_end(s + i, NULL);
            if (e) i = (size_t)(e - s) - 1;
#endif
        } else if ((c == '&' && s[i + 1] == '&') || (c == '|' && s[i + 1] == '|')) {
            i++;
        } else if (c == '&' && i > 0 && s[i - 1] == '>') {
            /* the `&` of `2>&1`, not a background marker */
        } else if (c == '&') {
            lone++;
            amp = i;
#ifndef SHELL_SH
        } else if (c == '|' || c == '<' || c == '>') {
            op = 1;
#endif
        }
    }
    if (!lone) return SHELL_AMP_NONE;
#ifdef SHELL_SH
    if (lone > 1) return SHELL_AMP_REFUSED;
#else
    if (lone > 1 || op) return SHELL_AMP_REFUSED;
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
