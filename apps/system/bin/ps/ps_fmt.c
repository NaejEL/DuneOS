#include "ps_fmt.h"

#include <stdio.h>
#include <string.h>

typedef enum { COL_PID, COL_PPID, COL_USER, COL_TIME, COL_COMM, COL_ARGS } col_t;

#define MAX_COLS 6

static const struct { const char *key; const char *head; int width; int left; } s_cols[] = {
    [COL_PID]  = { "pid",  "PID",     5, 0 },
    [COL_PPID] = { "ppid", "PPID",    5, 0 },
    [COL_USER] = { "user", "USER",    8, 1 },
    [COL_TIME] = { "time", "TIME",    6, 0 },
    [COL_COMM] = { "comm", "COMMAND", 15, 1 },
    [COL_ARGS] = { "args", "COMMAND", 15, 1 },
};

static int parse_columns(const char *list, col_t *cols)
{
    int n = 0;
    while (*list) {
        const char *end = strchr(list, ',');
        size_t len = end ? (size_t)(end - list) : strlen(list);
        int found = -1;
        for (unsigned i = 0; i < sizeof s_cols / sizeof s_cols[0]; i++)
            if (strlen(s_cols[i].key) == len && strncmp(s_cols[i].key, list, len) == 0) found = (int)i;
        if (found < 0 || n == MAX_COLS) return -1;
        cols[n++] = (col_t)found;
        list = end ? end + 1 : list + len;
    }
    return n;
}

static void cell(char *out, size_t cap, col_t c, int last, const char *text)
{
    if (last) snprintf(out, cap, "%s", text);
    else if (s_cols[c].left) snprintf(out, cap, "%-*s", s_cols[c].width, text);
    else snprintf(out, cap, "%*s", s_cols[c].width, text);
}

static void row(const col_t *cols, int ncols, const ps_proc_t *p, char *line, size_t cap,
                int header)
{
    size_t at = 0;
    line[0] = '\0';
    for (int i = 0; i < ncols; i++) {
        char text[72], piece[96];
        if (header) {
            snprintf(text, sizeof text, "%s", s_cols[cols[i]].head);
        } else {
            switch (cols[i]) {
            case COL_PID:  snprintf(text, sizeof text, "%d", p->pid); break;
            case COL_PPID: snprintf(text, sizeof text, "1"); break;
            case COL_USER: snprintf(text, sizeof text, "root"); break;
            case COL_TIME: snprintf(text, sizeof text, "0:00"); break;
            default:       snprintf(text, sizeof text, "%s", p->name); break;
            }
        }
        cell(piece, sizeof piece, cols[i], i == ncols - 1, text);
        int w = snprintf(line + at, cap - at, "%s%s", i ? " " : "", piece);
        if (w < 0 || (size_t)w >= cap - at) return;
        at += (size_t)w;
    }
}

int ps_run(int argc, char **argv, const ps_proc_t *procs, int n, ps_say_fn say, void *ctx)
{
    col_t cols[MAX_COLS] = { COL_PID, COL_USER, COL_TIME, COL_COMM };
    int ncols = 4;

    int i = 1;
    for (; i < argc; i++) {
        const char *a = argv[i];
        if (a[0] != '-' || !a[1]) break;
        if (strcmp(a, "--") == 0) { i++; break; }
        if (a[1] != 'o') {
            char line[96];
            snprintf(line, sizeof line, "ps: invalid option -- '%c'", a[1]);
            say(line, 1, ctx);
            say(PS_USAGE, 1, ctx);
            return PS_EXIT_USAGE;
        }
        const char *list = a[2] ? a + 2 : (i + 1 < argc ? argv[++i] : "");
        ncols = parse_columns(list, cols);
        if (ncols <= 0) {
            char msg[32];
            snprintf(msg, sizeof msg, "ps: bad -o argument");
            say(msg, 1, ctx);
            say(PS_USAGE, 1, ctx);
            return PS_EXIT_USAGE;
        }
    }
    if (i < argc) {
        say(PS_USAGE, 1, ctx);
        return PS_EXIT_USAGE;
    }

    char line[160];
    row(cols, ncols, NULL, line, sizeof line, 1);
    say(line, 0, ctx);
    for (int k = 0; k < n; k++) {
        row(cols, ncols, &procs[k], line, sizeof line, 0);
        say(line, 0, ctx);
    }
    return PS_EXIT_OK;
}
