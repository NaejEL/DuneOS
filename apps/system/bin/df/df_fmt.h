#pragma once

/*
 * df's pure half: its flags, the /proc/mounts reader and the table, so the host suite
 * runs the shipped code (tests/host/test_df_fmt.c).
 *
 * The Filesystem column is the backend's type name (littlefs, vfat, tmpfs): no block
 * device node exists to name instead, and Linux prints the type for a tmpfs too. A
 * mount with no block accounting (/tmp, /proc, /sys) is left out of the full listing as
 * Linux leaves out a zero-block file system, listed with zeros and `-` under -a, and named
 * on its own it prints zeros and `-`.
 */

#include <stddef.h>
#include <stdint.h>

#define DF_EXIT_OK     0
#define DF_EXIT_FAIL   1
#define DF_EXIT_USAGE  1

#define DF_USAGE "usage: df [-ahk] [PATH...]"

#define DF_TYPE_MAX 16
#define DF_DIR_MAX  32

typedef struct {
    char type[DF_TYPE_MAX];
    char dir[DF_DIR_MAX];
} df_mount_t;

/* The text of /proc/mounts: one entry per line, `<fs> <dir> <type> ...`. Returns how many
 * entries were filled (at most `max`). */
int df_parse_mounts(const char *text, df_mount_t *out, int max);

/* The mount that holds `path`: the longest dir that is `path` or a parent of it. NULL when
 * there is none. */
const df_mount_t *df_mount_for(const df_mount_t *mounts, int n, const char *path);

typedef struct {
    const df_mount_t *mounts;
    int               n_mounts;
    const char       *cwd;
    /* Whether the operand names something that exists. */
    int  (*exists)(void *ctx, const char *path);
    /* 0 with the sizes in bytes, or -errno when the path has no block accounting. */
    int  (*info)(void *ctx, const char *path, uint64_t *total, uint64_t *freeb);
    void (*say)(const char *line, int is_error, void *ctx);
    void *ctx;
} df_env_t;

/* argv[0] is "df". Returns DF_EXIT_OK, DF_EXIT_FAIL when an operand could not be read, or
 * DF_EXIT_USAGE. */
int df_run(const df_env_t *env, int argc, char **argv);
