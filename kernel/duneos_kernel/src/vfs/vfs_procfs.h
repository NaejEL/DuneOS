#pragma once

#include "vfs_attrfs.h"

/* /proc (ADR 084): meminfo, mounts, mtd, net/route and <pid>/status, read-only. */
extern const duneos_vfs_backend_t duneos_procfs_backend;
attrfs_t *duneos_procfs_fs(void);

/* Mounts /sys and /proc. Boot code, after /dev. A failure is logged and not fatal: the
 * system runs without the attribute trees. */
int duneos_vfs_mount_pseudofs(void);
