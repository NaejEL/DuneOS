#pragma once

#include <stddef.h>
#include <stdint.h>

/*
 * Call-time permission decision for the filesystem calls: FS_WRITE on the
 * mutating ones (PERM-01, ADR 046), FS_READ and the device-node bits
 * (PERM-02, ADR 047).
 *
 * Pure: no ESP-IDF, no FreeRTOS, no I/O, so tests/host/test_fs_perm.c compiles
 * the shipped source. The caller supplies the permissions it attributes to the
 * running app; supervisor.c does that attribution.
 */

/* What duneos_fs_perm_needed() returns for an open of a device node ADR 047's
 * table does not list: refused whatever the permissions, all bits included. */
#define DUNEOS_FS_PERM_UNMAPPED UINT32_MAX

typedef enum {
    DUNEOS_FS_OP_OPEN,
    DUNEOS_FS_OP_UNLINK,
    DUNEOS_FS_OP_RENAME,
    DUNEOS_FS_OP_MKDIR,
    DUNEOS_FS_OP_RMDIR,
    DUNEOS_FS_OP_STAT,
    DUNEOS_FS_OP_OPENDIR,
} duneos_fs_op_t;

/*
 * The DUNEOS_PERM_* bits `op` on `path` needs; 0 when it needs none.
 *
 * A path that begins with "/dev/" and has no ".." component is a device
 * path. open of a device path needs only the bit its node maps to in ADR
 * 047's table, whatever the flags, or nothing for a node the table lists as
 * exempt; a node the table does not list returns DUNEOS_FS_PERM_UNMAPPED,
 * which no permission set satisfies. stat and opendir of "/dev" or of a
 * device path need nothing.
 *
 * Anywhere else, open needs FS_READ when its access mode reads (O_RDONLY,
 * O_RDWR) and FS_WRITE when it writes (O_WRONLY, O_RDWR) or `flags` holds
 * O_CREAT, O_TRUNC or O_APPEND; stat and opendir need FS_READ. unlink,
 * rename, mkdir and rmdir need FS_WRITE, device paths included. A relative
 * or NULL path is never a device path.
 */
uint32_t duneos_fs_perm_needed(duneos_fs_op_t op, const char *path, int flags);

/* 0 when `perms` hold every bit duneos_fs_perm_needed() asks for, else
 * -EACCES; always -EACCES for DUNEOS_FS_PERM_UNMAPPED. */
int duneos_fs_perm_check(uint32_t perms, duneos_fs_op_t op,
                         const char *path, int flags);

/* Short name of `op` for log lines. */
const char *duneos_fs_op_name(duneos_fs_op_t op);

/*
 * `bits` as abi.h short names joined by '|' ("FS_READ|FS_WRITE"), with one
 * "?" standing for every bit abi.h does not define; "" for 0. Always
 * NUL-terminates when outsz > 0, truncating if needed.
 */
void duneos_perm_names(uint32_t bits, char *out, size_t outsz);
