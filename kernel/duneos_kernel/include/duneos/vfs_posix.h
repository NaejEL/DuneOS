#pragma once

#include <dirent.h>
#include <stdbool.h>
#include <sys/select.h>
#include <sys/stat.h>
#include <sys/types.h>

#include "duneos/vfs_dispatch.h"

/*
 * The libc side of the native VFS (ADR 062, stage S1): the one instance of the
 * dispatch, and the entry points that reach it.
 *
 * libc's syscall layer is linked to it with --wrap (kernel CMakeLists.txt): the
 * kernel's own open/read/fopen, ESP-IDF's console and every app export arrive in
 * duneos_vfs_* with a native fd. The esp_vfs fds behind the ESP-IDF console devices
 * are the passthrough backend's handles and never leave it.
 *
 * The duneos_* functions below are the libc-signature exports of the symbol and
 * API tables for the calls that need no kernel-side bookkeeping. They set errno.
 */

/* The instance. It is ready before duneos_vfs_init(): the first call builds it, so
 * ESP-IDF's startup output and klog can write before the filesystems mount. */
duneos_vfs_t *duneos_vfs_get(void);

/* Mounts a native backend at `path` (devfs at /dev, tmpfs at /tmp, the file
 * systems at /, /data and /sd). Boot code only, before any task uses the path.
 * 0, or -errno as duneos_vfs_mount. */
int duneos_vfs_mount_native(const char *path, const duneos_vfs_backend_t *backend, void *ctx);

/* The supervisor's side of ADR 060: a stop request wakes the waits `task` is in,
 * and a deleted task's waiters are freed. Each returns how many. */
int duneos_vfs_task_wake(const void *task);
int duneos_vfs_task_reap(const void *task);

/* What a child of a terminal's owner does with fd 0 (ADR 087, tty_stdin.h): each answers true
 * when it served the call. poll() reaches the select hook, being select() underneath. NULL
 * until the supervisor starts. */
typedef struct {
    bool (*fcntl)(int cmd, int arg, int *rc);
    bool (*ioctl)(int cmd, void *arg, int *rc);
    bool (*select)(int nfds, fd_set *r, fd_set *w, fd_set *e, struct timeval *tv, int *rc);
} duneos_stdin_hooks_t;

void duneos_vfs_set_stdin_hooks(const duneos_stdin_hooks_t *hooks);

off_t          duneos_lseek(int fd, off_t off, int whence);
int            duneos_fstat(int fd, struct stat *st);
int            duneos_fcntl(int fd, int cmd, ...);
int            duneos_ioctl(int fd, int cmd, ...);
int            duneos_unlink(const char *path);
int            duneos_rename(const char *from, const char *to);
int            duneos_mkdir(const char *path, mode_t mode);
int            duneos_rmdir(const char *path);
struct dirent *duneos_readdir(DIR *dir);
