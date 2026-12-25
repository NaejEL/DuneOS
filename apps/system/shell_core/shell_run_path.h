/*
 * shell_run_path.h — where a command word is looked up: $PATH, for apps, scripts and
 * the hand-off to `sh` alike (SHELL-RUN-01).
 *
 * Pure: whether a file exists comes in through a callback, so shell_cmds.c
 * includes this header and tests/host/test_shell_run_path.c drives it with a
 * fake filesystem.
 */
#ifndef SHELL_RUN_PATH_H
#define SHELL_RUN_PATH_H

#include <stddef.h>
#include <stdio.h>
#include <string.h>

/* The loader's scan order (loader.c s_scan_dirs): flash before SD, bin before apps. */
#define SHELL_DEFAULT_PATH "/bin:/sd/bin:/sd/apps"

typedef int (*shell_run_exists_fn)(void *ctx, const char *path);

/* `file` (it carries its extension already) in the directories of `path`, in order;
 * an unset or empty `path` is the default. An empty element is skipped. 1 with the
 * full path in `out`, 0 when it is in none, -1 when `out` is too small. */
static inline int shell_path_find(const char *path, const char *file, char *out, size_t cap,
                                  shell_run_exists_fn exists, void *ctx)
{
    const char *p = path && path[0] ? path : SHELL_DEFAULT_PATH;
    for (;;) {
        const char *e = strchr(p, ':');
        int len = e ? (int)(e - p) : (int)strlen(p);
        if (len > 0) {
            if ((size_t)snprintf(out, cap, "%.*s/%s", len, p, file) >= cap) return -1;
            if (exists(ctx, out)) return 1;
        }
        if (!e) return 0;
        p = e + 1;
    }
}

/* A command word: ".dap" appended unless typed. A name with no slash is looked up
 * in `path`: 1 with the first existing full path in `out`. Otherwise 0 with the word
 * (".dap" appended) in `out`, for the caller to use as given (absolute) or resolve
 * against its cwd; a name that is nowhere in `path` stays in `out` as it was typed.
 * -1 when `out` is too small. */
static inline int shell_run_resolve(const char *arg, const char *path, char *out, size_t cap,
                                    shell_run_exists_fn exists, void *ctx)
{
    size_t n = strlen(arg);
    const char *fmt = n >= 4 && strcmp(arg + n - 4, ".dap") == 0 ? "%s" : "%s.dap";
    if (strchr(arg, '/')) return (size_t)snprintf(out, cap, fmt, arg) >= cap ? -1 : 0;

    char name[128];
    if ((size_t)snprintf(name, sizeof(name), fmt, arg) >= sizeof(name)) return -1;
    int found = shell_path_find(path, name, out, cap, exists, ctx);
    if (found == 0) strcpy(out, name);
    return found;
}

typedef enum {
    SHELL_SCRIPT_TOOLONG = -1,
    SHELL_SCRIPT_MISSING = 0,   /* no slash and in none of the directories of the path */
    SHELL_SCRIPT_FOUND   = 1,   /* `out` is the full path */
    SHELL_SCRIPT_PATH    = 2,   /* has a slash: `arg` as given, for the caller's cwd; `out` untouched */
} shell_script_find_t;

/* Where the script `arg` (a word ending in .sh) lives. A word with a slash is a
 * path, used as given; one without is looked up in `path`, in order, and never in
 * the cwd. ".dap" is never appended. */
static inline shell_script_find_t shell_script_resolve(const char *arg, const char *path, char *out,
                                                       size_t cap, shell_run_exists_fn exists,
                                                       void *ctx)
{
    if (strlen(arg) >= cap) return SHELL_SCRIPT_TOOLONG;
    if (strchr(arg, '/')) return SHELL_SCRIPT_PATH;
    int found = shell_path_find(path, arg, out, cap, exists, ctx);
    return found < 0 ? SHELL_SCRIPT_TOOLONG : found ? SHELL_SCRIPT_FOUND : SHELL_SCRIPT_MISSING;
}

#endif
