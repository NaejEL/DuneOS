#pragma once

#include <stdbool.h>

#include "duneos/vfs_backend.h"

/*
 * The native VFS mount table (ADR 062). Pure: no ESP-IDF, no heap, no lock.
 * The caller owns the table and serialises writers; resolve is read-only.
 *
 * A path belongs to the mount with the longest prefix that ends on a path
 * component boundary. The root mount ("/") matches everything nothing longer
 * claims, so "/sdx" is a root path while "/sd/x" is an "/sd" path.
 */

#define DUNEOS_VFS_MOUNT_MAX       14   /* 8 file systems and 5 console points; test_vfs_mount_table.py counts them */
#define DUNEOS_VFS_MOUNT_PATH_MAX  16   /* longest mount point, NUL included */

typedef struct {
    char                        path[DUNEOS_VFS_MOUNT_PATH_MAX];
    const duneos_vfs_backend_t *backend;
    void                       *ctx;
} duneos_vfs_mount_t;

typedef struct {
    duneos_vfs_mount_t m[DUNEOS_VFS_MOUNT_MAX];   /* in mount order, no gaps */
    int                count;
} duneos_vfs_mounts_t;

typedef struct {
    const duneos_vfs_mount_t *mount;
    /* Points into the caller's path: what follows the mount point, "/" when
     * nothing does. For the root mount and for a backend with `whole_path`,
     * the whole path. */
    const char               *rest;
} duneos_vfs_match_t;

void duneos_vfs_mounts_init(duneos_vfs_mounts_t *t);

/* "/" is the root. Any other point is absolute, has no trailing slash and no
 * empty, "." or ".." component. -EINVAL for a bad point or backend, -EEXIST
 * when it is mounted, -ENOSPC when the table is full. */
int duneos_vfs_mount(duneos_vfs_mounts_t *t, const char *path,
                     const duneos_vfs_backend_t *backend, void *ctx);

/* -ENOENT when `path` is not a mount point. The caller closes what is open
 * on it first. */
int duneos_vfs_unmount(duneos_vfs_mounts_t *t, const char *path);

/* -EINVAL for a relative path, -ENOENT when no mount claims it (no root). */
int duneos_vfs_resolve(const duneos_vfs_mounts_t *t, const char *path,
                       duneos_vfs_match_t *out);

/* The idx-th mounted file system, in mount order, or NULL past the last: what `mount` lists. Left
 * out: the console devices, which are mounts under /dev, and one whose medium is out. */
const duneos_vfs_mount_t *duneos_vfs_mounts_nth(const duneos_vfs_mounts_t *t, unsigned idx);

/* Whether the medium behind the mount is there now. */
bool duneos_vfs_mount_live(const duneos_vfs_mount_t *m);

/* Copies up to `max` entries of the table in mount order; returns how many exist. */
int duneos_vfs_mounts_list(const duneos_vfs_mounts_t *t, duneos_vfs_mount_t *out, int max);
