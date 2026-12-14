/*
 * shell_run_path.h — where `run <name>` looks for an app (TMPFS-03).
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
static const char *const SHELL_RUN_DIRS[] = { "/bin", "/sd/bin", "/sd/apps", NULL };

typedef int (*shell_run_exists_fn)(void *ctx, const char *path);

/* A name with no slash is looked up in SHELL_RUN_DIRS, ".dap" appended when
 * missing: returns 1 with the first existing full path in `out`. Otherwise
 * returns 0 with the name (".dap" appended) in `out`, for the caller to use as
 * given (absolute) or resolve against its cwd. -1 when `out` is too small. */
static inline int shell_run_resolve(const char *arg, char *out, size_t cap,
                                    shell_run_exists_fn exists, void *ctx)
{
    size_t n = strlen(arg);
    int has_ext = n >= 4 && strcmp(arg + n - 4, ".dap") == 0;
    if ((size_t)snprintf(out, cap, has_ext ? "%s" : "%s.dap", arg) >= cap) return -1;
    if (strchr(arg, '/')) return 0;

    char name[128];
    if (strlen(out) >= sizeof(name)) return -1;
    strcpy(name, out);
    for (int i = 0; SHELL_RUN_DIRS[i]; i++) {
        if ((size_t)snprintf(out, cap, "%s/%s", SHELL_RUN_DIRS[i], name) >= cap) return -1;
        if (exists(ctx, out)) return 1;
    }
    strcpy(out, name);
    return 0;
}

#endif
