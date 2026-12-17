#pragma once

#include "duneos/vfs_mount.h"

/*
 * Mounts the SDK's console passthrough (duneos_platform_console_backend()) at
 * the device names the SDK's console and stdio open under /dev. They stay the
 * SDK's: devfs, mounted at /dev, would otherwise take their paths. The names are
 * the ones fs_perm.c maps to the UART bit.
 *
 * A NULL backend mounts nothing, and those names then fail as any unknown /dev
 * name does. Returns 0, or the first mount error as -errno.
 */
int duneos_vfs_mount_console(duneos_vfs_mounts_t *t, const duneos_vfs_backend_t *backend);
