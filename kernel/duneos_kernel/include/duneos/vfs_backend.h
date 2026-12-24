#pragma once

#include <dirent.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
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
 * nothing is left); the console passthrough (whole_path) gets the whole path.
 *
 * Directory streams are the one exception to -errno: readdir returns the entry
 * or NULL, and leaves errno alone at the end of the stream, as readdir() does.
 * opendir reports its error through `err` (a positive errno) since NULL is its
 * failure value.
 *
 * select works on backend handles: the dispatch has already translated the fd
 * sets, and refuses a set that spans two backends.
 *
 * A backend that has `poll` is waited on by the native wait queues (ADR 062,
 * decision 5): select() and poll() ask it `poll` for the readiness of each
 * handle and block on the queue, and it raises readiness through
 * duneos_vfs_notify. Devfs, tmpfs and the lwIP sockets (S3) are such backends, so
 * one call waits on all of them together. A backend without `poll` (the esp_vfs
 * console devices) is waited on through its own `select`; a set mixing the two is
 * refused (-EINVAL).
 *
 * `whole_path` is for a backend mounted below "/" that still wants the full path
 * rather than the part after its mount point: the esp_vfs console devices, whose
 * esp_vfs registration is keyed on that full path. Such a backend's write runs in a
 * kernel section, since the SDK holds its own locks across it; its read waits for data
 * outside any section, in slices that look at a stop, and runs only the read itself in one
 * (duneos_vfs_console_read).
 */
typedef struct duneos_vfs_backend {
    const char *name;
    bool        whole_path;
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
    /* The DUNEOS_VFS_WAIT_* kinds (vfs_wait.h) of `kinds` that `handle` is ready
     * for now, or -errno. Never blocks. */
    int     (*poll)(void *ctx, int handle, uint32_t kinds);
    int     (*stat)(void *ctx, const char *path, struct stat *st);
    int     (*unlink)(void *ctx, const char *path);
    int     (*rename)(void *ctx, const char *from, const char *to);
    int     (*mkdir)(void *ctx, const char *path, int mode);
    int     (*rmdir)(void *ctx, const char *path);
    void   *(*opendir)(void *ctx, const char *path, int *err);
    struct dirent *(*readdir)(void *ctx, void *dir);
    int     (*closedir)(void *ctx, void *dir);
    /* read and write of this backend wait for a peer (a device, a pipe, a socket) and
     * take the supervisor's safe points themselves: the dispatch does not put them in
     * a kernel section. Every other call of every backend runs in one (ADR 060). */
    bool    waits;
} duneos_vfs_backend_t;

/*
 * The hooks the supervisor installs at boot to make a call a kernel section
 * (duneos_supervisor_io_enter/leave). NULL, and a no-op, until then and in the host
 * suites that do not link a supervisor.
 */
extern void (*duneos_vfs_section_enter_hook)(void);
extern void (*duneos_vfs_section_leave_hook)(void);

/* True while a stop is requested for the calling task. The supervisor installs it; NULL until
 * then and in the host suites that do not link one. The console read looks at it between two
 * slices of its wait (duneos_vfs_console_read). */
extern bool (*duneos_vfs_stop_hook)(void);

/* True when a section was opened for a call to `be`; pass it to _end. `wait_op`: the
 * call is a read or a write. */
bool duneos_vfs_section_begin(const duneos_vfs_backend_t *be, bool wait_op);
void duneos_vfs_section_end(bool opened);
