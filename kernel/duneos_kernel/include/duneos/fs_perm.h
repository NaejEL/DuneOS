#pragma once

#include <stdint.h>

/*
 * FS_WRITE decision for the mutating filesystem calls (PERM-01, ADR 046).
 *
 * Pure: no ESP-IDF, no FreeRTOS, no I/O, so tests/host/test_fs_perm.c compiles
 * the shipped source. The caller supplies the permissions it attributes to the
 * running app; supervisor.c does that attribution.
 */

typedef enum {
    DUNEOS_FS_OP_OPEN,
    DUNEOS_FS_OP_UNLINK,
    DUNEOS_FS_OP_RENAME,
    DUNEOS_FS_OP_MKDIR,
    DUNEOS_FS_OP_RMDIR,
} duneos_fs_op_t;

/*
 * 0 when `perms` allow `op`, else -EACCES.
 *
 * unlink, rename, mkdir and rmdir need DUNEOS_PERM_FS_WRITE. open needs it
 * when `flags` holds any of O_WRONLY, O_RDWR, O_CREAT, O_TRUNC or O_APPEND,
 * except on a path that begins with "/dev/" and has no ".." component: device
 * nodes are gated by their own bits, not FS_WRITE. A relative path is never
 * exempt. `path` is read for open only, and may be NULL.
 */
int duneos_fs_perm_check(uint32_t perms, duneos_fs_op_t op,
                         const char *path, int flags);

/* Short name of `op` for log lines. */
const char *duneos_fs_op_name(duneos_fs_op_t op);
