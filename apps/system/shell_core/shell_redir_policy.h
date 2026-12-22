/*
 * shell_redir_policy.h — what the shell does when a write into a pipeline
 * scratch file or a `>` / `>>` target fails (TMPFS-02, ADR 034 addendum).
 *
 * Pure decisions, no I/O: shell_cmds.c includes it, and so does
 * tests/host/test_shell_redir_policy.c.
 */
#ifndef SHELL_REDIR_POLICY_H
#define SHELL_REDIR_POLICY_H

#include <stddef.h>
#include <stdio.h>
#include <string.h>

typedef enum {
    REDIR_KEEP,
    REDIR_UNLINK,
    REDIR_TRUNCATE,
} redir_cleanup_t;

/* A later stage must not start once a write failed: the half-written scratch
 * still holds the RAM that stage needs to load. */
static inline int pipeline_continues(int sink_failed)
{
    return !sink_failed;
}

static inline int redir_path_in_tmp(const char *path)
{
    return strncmp(path, "/tmp/", 5) == 0 && path[5] != '\0';
}

/* `existed` and `pre_size` describe the target before the command ran. A `>`
 * truncates on open, so nothing of the old content survives to be restored. */
static inline redir_cleanup_t redir_cleanup(const char *path, int append,
                                            int existed, size_t pre_size,
                                            int write_failed)
{
    if (!write_failed || !redir_path_in_tmp(path)) {
        return REDIR_KEEP;
    }
    (void)pre_size;
    return (append && existed) ? REDIR_TRUNCATE : REDIR_UNLINK;
}


typedef struct {
    void *ctx;
    int  (*close_fd)(void *ctx, int fd);
    int  (*unlink_path)(void *ctx, const char *path);
    int  (*truncate_fd)(void *ctx, int fd, size_t size);
    void (*say)(void *ctx, const char *line);
} redir_ops_t;

#define REDIR_DIAG_FAILED "shell: write to redirection target failed (/tmp full?)"

/* A buffering file system (FAT) takes its first disk write at close(): a close
 * that fails is a write that was lost, and the stage must say so. */
__attribute__((noinline, unused))
static int redir_close_checked(const redir_ops_t *ops, int fd, const char *path)
{
    int rc = ops->close_fd(ops->ctx, fd);
    if (rc == 0) return 0;
    char msg[256];
    snprintf(msg, sizeof(msg), "shell: %s: write failed on close (error %d)", path, -rc);
    ops->say(ops->ctx, msg);
    return rc;
}

/* `to_target` is a `>` / `>>` stage, otherwise `fd` is a scratch file. The
 * scratch files go first, so the RAM they hold is back before anything else
 * runs; the target is restored last, through its still-open fd when `>>`
 * needs a truncate. */
static inline void redir_write_failed(const redir_ops_t *ops, int fd,
                                      int to_target, const char *path,
                                      int append, int existed, size_t pre_size,
                                      const char *scratch_a,
                                      const char *scratch_b)
{
    if (!to_target) ops->close_fd(ops->ctx, fd);
    ops->unlink_path(ops->ctx, scratch_a);
    ops->unlink_path(ops->ctx, scratch_b);
    ops->say(ops->ctx, REDIR_DIAG_FAILED);
    if (!to_target) return;

    char msg[256];
    redir_cleanup_t how = redir_cleanup(path, append, existed, pre_size, 1);
    if (how == REDIR_TRUNCATE) {
        int rc = ops->truncate_fd(ops->ctx, fd, pre_size);
        ops->close_fd(ops->ctx, fd);
        snprintf(msg, sizeof(msg), rc == 0
                 ? "shell: %s restored (out of memory)"
                 : "shell: %s could not be restored (out of memory)", path);
        ops->say(ops->ctx, msg);
        return;
    }
    ops->close_fd(ops->ctx, fd);
    if (how == REDIR_UNLINK && ops->unlink_path(ops->ctx, path) == 0) {
        snprintf(msg, sizeof(msg), "shell: %s removed (out of memory)", path);
        ops->say(ops->ctx, msg);
    }
}

#endif
