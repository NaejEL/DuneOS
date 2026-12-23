#pragma once

/*
 * du's pure half: its flags and the walk over a tree, so the host suite runs the shipped
 * code over a fake filesystem (tests/host/test_du_walk.c).
 *
 * Sizes are in 1K blocks, rounded up per file; a directory adds nothing of its own. Each
 * directory is printed after what is under it, then the operand, as GNU du does; -s prints
 * only the operand.
 */

#include <stddef.h>
#include <stdint.h>

#define DU_EXIT_OK     0
#define DU_EXIT_FAIL   1
#define DU_EXIT_USAGE  1

#define DU_USAGE "usage: du [-s] [-h] [-k] [PATH...]"

#define DU_PATH_MAX   512
#define DU_MAX_DEPTH  16

typedef void (*du_visit_fn)(void *vctx, const char *name, int is_dir, uint64_t size);

typedef struct {
    const char *cwd;
    /* 0 with whether `path` is a directory and its size in bytes, or -errno. */
    int  (*stat)(void *ctx, const char *path, int *is_dir, uint64_t *size);
    /* Calls visit for every entry of the directory `path` (not . and ..). 0, or -errno.
     * `scratch` (DU_PATH_MAX bytes) is one buffer for the whole walk: a scan may build an
     * entry's path in it before the visit and must not keep it across one, so a deep tree
     * costs no buffer per level on the stack. */
    int  (*scan)(void *ctx, const char *path, char *scratch, du_visit_fn visit, void *vctx);
    void (*say)(const char *line, int is_error, void *ctx);
    void *ctx;
} du_env_t;

/* argv[0] is "du". With no operand the current directory is walked. */
int du_run(const du_env_t *env, int argc, char **argv);
