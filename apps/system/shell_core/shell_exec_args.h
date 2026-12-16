/*
 * shell_exec_args.h — the checked writer of /tmp/.exec_args and the refusal
 * the shell prints when it fails (SHELL-ARGS-01, ADR 059 addendum). No I/O of
 * its own: the file calls come in through an ops struct, so
 * tests/host/test_shell_exec_args.c compiles it.
 *
 * Format: cwd\nargc\nargv[0]\n...  A bin that reads argc == 0 never received
 * the file, which is why a launch must not go ahead without it.
 */
#ifndef SHELL_EXEC_ARGS_H
#define SHELL_EXEC_ARGS_H

#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <sys/types.h>

#include "shell_wait.h"

typedef struct {
    int     (*open)(void *ctx);
    ssize_t (*write)(void *ctx, const char *data, size_t len);
    int     (*close)(void *ctx);
    void    (*remove)(void *ctx);
    void    *ctx;
} exec_args_io_t;

static inline int exec_args_put(const exec_args_io_t *io, const char *s, size_t n)
{
    errno = 0;
    ssize_t w = io->write(io->ctx, s, n);
    if (w == (ssize_t)n) return 0;
    return errno ? -errno : -EIO;
}

/* 0, or -errno; the partial file is removed on any failure. */
static inline int exec_args_write(const exec_args_io_t *io, const char *cwd,
                                  int argc, char **argv)
{
    errno = 0;
    if (io->open(io->ctx) < 0) {
        int e = errno ? errno : EIO;
        io->remove(io->ctx);
        return -e;
    }
    char num[12];
    snprintf(num, sizeof(num), "%d\n", argc);

    int rc = exec_args_put(io, cwd, strlen(cwd));
    if (!rc) rc = exec_args_put(io, "\n", 1);
    if (!rc) rc = exec_args_put(io, num, strlen(num));
    for (int i = 0; !rc && i < argc; i++) {
        rc = exec_args_put(io, argv[i], strlen(argv[i]));
        if (!rc) rc = exec_args_put(io, "\n", 1);
    }
    errno = 0;
    if (io->close(io->ctx) < 0 && !rc) rc = errno ? -errno : -EIO;
    if (rc) io->remove(io->ctx);
    return rc;
}

/* Fills `out` with the one-line refusal for `rc` (-errno) and returns the exit
 * status of the command. `free_bytes` is only read for ENOSPC. */
static inline int exec_args_refusal(char *out, size_t n, const char *cmd, int rc,
                                    unsigned long free_bytes)
{
    if (rc == -ENOSPC)
        snprintf(out, n, "%s: cannot pass arguments (/tmp full, %lu B free) \xe2\x80\x94 command not run",
                 cmd, free_bytes);
    else
        snprintf(out, n, "%s: cannot pass arguments (%s) \xe2\x80\x94 command not run",
                 cmd, strerror(-rc));
    return SHELL_EXIT_NOEXEC;
}

#endif
