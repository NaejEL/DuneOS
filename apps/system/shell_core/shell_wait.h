/*
 * shell_wait.h — the pure decisions of "run a command as a child and wait for it"
 * (SHELL-SPAWN-01, ADR 059): exit statuses, the nesting bounds, and the console
 * bytes read while waiting. No I/O, so tests/host/test_shell_wait.c compiles it.
 */
#ifndef SHELL_WAIT_H
#define SHELL_WAIT_H

#include <string.h>

#include "shell_complete.h"

#define SHELL_EXIT_NOEXEC    126   /* the command was found but would not start */
#define SHELL_EXIT_NOTFOUND  127

/* A function call, `source`, a script run by name and `$(...)` each re-enter the
 * interpreter on the shell's own stack: the only frames that stay there while a
 * child runs (the child's own frames, the loader's run chain and the app body are
 * in its task). Every kind opens one level of one shared budget, and the kinds
 * with a bound of their own keep it. */
#define SHELL_NEST_SOURCE_MAX   1   /* `source` and scripts run by name */
#define SHELL_NEST_CAPTURE_MAX  2
#define SHELL_NEST_DEPTH_MAX    3   /* levels open below the typed line, of any kind */

/* Pipelines live at once: the one the operator typed and one per level below it. */
#define SHELL_PIPE_LEVELS       (1 + SHELL_NEST_DEPTH_MAX)

/* Another level fits when `depth` levels are already open. */
static inline int shell_nest_ok(int depth, int max)
{
    return depth >= 0 && depth < max;
}

/* The status of a command whose duneos_child_spawn returned `rc` (0 or -errno). */
static inline int shell_spawn_status(int rc)
{
    return rc == 0 ? 0 : SHELL_EXIT_NOEXEC;
}

/* Bytes read from the console while a child runs and not meant for it: kept, in
 * order, for the next line the editor reads. One line's worth, no more. */
#define SHELL_AHEAD_MAX 256

typedef struct {
    char buf[SHELL_AHEAD_MAX];
    int  len;
} shell_ahead_t;

/* Scans a chunk read while waiting. 1 when it holds Ctrl-C (0x03); every other
 * byte is appended to `a`, up to its bound. */
static inline int shell_ahead_scan(shell_ahead_t *a, const char *chunk, int n)
{
    int ctrl_c = 0;
    for (int i = 0; i < n; i++) {
        if (chunk[i] == 0x03) { ctrl_c = 1; continue; }
        if (a->len < SHELL_AHEAD_MAX) a->buf[a->len++] = chunk[i];
    }
    return ctrl_c;
}

/* The oldest kept byte, or 0 when none is left. */
static inline int shell_ahead_pop(shell_ahead_t *a, char *c)
{
    if (a->len <= 0) return 0;
    *c = a->buf[0];
    a->len--;
    memmove(a->buf, a->buf + 1, (size_t)a->len);
    return 1;
}

/* A pipeline of two to SHELL_STREAM_MAX stages runs its stages together, each in
 * its own task, the output of one feeding the next through a bounded buffer
 * (ADR 059). Anything else (a builtin stage, a command the shell cannot name
 * before expanding it, a redirection in the middle, a longer pipeline) takes the
 * serial path through /tmp. */
#define SHELL_STREAM_MAX 4

/* The first word of a stage when it is a plain command name — letters, digits
 * and `_ . + - /` — so the decision is made before any expansion has side effects.
 * 1 and the word in `out`, or 0. */
static inline int shell_plain_word(const char *stage, char *out, size_t n)
{
    while (*stage == ' ' || *stage == '\t') stage++;
    size_t k = 0;
    while (*stage && *stage != ' ' && *stage != '\t' && *stage != '<' && *stage != '>') {
        char c = *stage;
        int  ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
                  c == '_' || c == '.' || c == '+' || c == '-'
#ifndef SHELL_OLD
                  || c == '/'
#endif
                  ;
        if (!ok || k + 1 >= n) return 0;
        out[k++] = c;
        stage++;
    }
    out[k] = '\0';
    return k > 0;
}

/* Stage `i` of `ns` may take part in a streaming pipeline given its redirections:
 * `<` only on the first, `>`/`>>` only on the last. */
static inline int shell_stream_redirs_ok(int i, int ns, int has_in, int has_out)
{
    if (has_in && i != 0) return 0;
    if (has_out && i != ns - 1) return 0;
    return 1;
}

/* Splits `stmt` in place at its top-level `|` (not `||`; quotes and `( ... )`
 * groups skipped) into `stages`, at most `max`. The stage count. */
static inline int shell_pipe_split(char *stmt, char **stages, int max)
{
    int   ns = 0;
    char *p = stmt;
    stages[ns++] = p;
    while (*p && ns < max) {
        if (*p == '\'' || *p == '"') { char q = *p++; while (*p && *p != q) p++; if (*p) p++; continue; }
#ifdef SHELL_SH
        if (*p == '(') { const char *e = shell_paren_end(p, NULL); if (e) { p = (char *)e; continue; } }
#endif
        if (*p == '|' && p[1] != '|') { *p++ = '\0'; stages[ns++] = p; continue; }
        p++;
    }
    return ns;
}

/* Whether `stage` redirects its input (`<`) and its output (`>`), quotes and
 * groups skipped. */
static inline void shell_stage_redirs(const char *stage, int *has_in, int *has_out)
{
    *has_in = *has_out = 0;
    for (const char *p = stage; *p; p++) {
        if (*p == '\'' || *p == '"') { char q = *p++; while (*p && *p != q) p++; if (!*p) break; }
#ifdef SHELL_SH
        else if (*p == '(') { const char *e = shell_paren_end(p, NULL); if (e) p = e - 1; }
#endif
        else if (*p == '<') *has_in = 1;
        else if (*p == '>') *has_out = 1;
    }
}

/* Every stage of `ns` (1 to SHELL_STREAM_MAX) names a plain command that `ext_ok`
 * accepts and redirects only where shell_stream_redirs_ok allows: the pipeline
 * can run as a set of children. */
static inline int shell_stream_ok(char **stages, int ns, int (*ext_ok)(const char *word))
{
    if (ns < 1 || ns > SHELL_STREAM_MAX) return 0;
    for (int i = 0; i < ns; i++) {
        char word[48];
        int  in, out;
        shell_stage_redirs(stages[i], &in, &out);
        if (!shell_stream_redirs_ok(i, ns, in, out)) return 0;
        if (!shell_plain_word(stages[i], word, sizeof(word)) || !ext_ok(word)) return 0;
    }
    return 1;
}

#define SHELL_STREAM_INPUT "/dev/shellpipe"

/* Precedes a `<` file in a bin's argv: <duneos/bin_args.h> opens it as stdin. */
#define SHELL_STDIN_MARK "\x1e<"

/* The input file stage `i` of a streaming pipeline is handed: its own `<` file
 * on the first stage, the previous stage's pipe on every other one (a middle
 * stage included — without it that stage reads fd 0, which is not the pipe). */
static inline const char *shell_stream_stage_input(int i, const char *rin)
{
    if (i == 0) return (rin && rin[0]) ? rin : NULL;
    return SHELL_STREAM_INPUT;
}

#endif
