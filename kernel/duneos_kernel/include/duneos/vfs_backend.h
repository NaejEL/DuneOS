#pragma once

#include <dirent.h>
#include <stddef.h>
#include <sys/select.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <sys/types.h>

/*
 * What the native VFS asks of a filesystem or device backend (ADR 062).
 *
 * Every member is optional: the dispatch answers -ENOSYS for a missing one, as
 * esp_vfs does. A member returns 0 or a count on success and -errno on failure
 * (ADR 001). `handle` is the backend's own descriptor: it never reaches an app.
 * Path members receive the path with the mount point stripped ("/" when
 * nothing is left); the esp_vfs passthrough is mounted at "/" and gets the whole
 * path.
 *
 * Directory streams are the one exception to -errno: readdir returns the entry
 * or NULL, and leaves errno alone at the end of the stream, as readdir() does.
 * opendir reports its error through `err` (a positive errno) since NULL is its
 * failure value.
 *
 * select works on backend handles: the dispatch has already translated the fd
 * sets, and refuses a set that spans two backends.
 */
typedef struct duneos_vfs_backend {
    const char *name;
    int     (*open)(void *ctx, const char *path, int flags, int mode);
    int     (*close)(void *ctx, int handle);
    ssize_t (*read)(void *ctx, int handle, void *buf, size_t n);
    ssize_t (*write)(void *ctx, int handle, const void *buf, size_t n);
    off_t   (*lseek)(void *ctx, int handle, off_t off, int whence);
    int     (*fstat)(void *ctx, int handle, struct stat *st);
    int     (*fcntl)(void *ctx, int handle, int cmd, int arg);
    int     (*ioctl)(void *ctx, int handle, int cmd, void *arg);
    int     (*fsync)(void *ctx, int handle);
    int     (*select)(void *ctx, int nfds, fd_set *r, fd_set *w, fd_set *e,
                      struct timeval *tv);
    int     (*stat)(void *ctx, const char *path, struct stat *st);
    int     (*unlink)(void *ctx, const char *path);
    int     (*rename)(void *ctx, const char *from, const char *to);
    int     (*mkdir)(void *ctx, const char *path, int mode);
    int     (*rmdir)(void *ctx, const char *path);
    void   *(*opendir)(void *ctx, const char *path, int *err);
    struct dirent *(*readdir)(void *ctx, void *dir);
    int     (*closedir)(void *ctx, void *dir);
} duneos_vfs_backend_t;
