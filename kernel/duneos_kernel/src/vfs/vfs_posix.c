/*
 * The libc boundary of the native VFS (ADR 062, stage S1).
 *
 * Each __wrap_ function replaces a libc syscall-layer symbol at link time (the
 * --wrap list in CMakeLists.txt); the originals stay reachable as __real_ for
 * the esp_vfs passthrough. This is the only file that turns a -errno into errno.
 *
 * The instance below is built by its first use, not by duneos_vfs_init(): ESP-IDF
 * opens the console and writes its startup log through these calls before any
 * DuneOS code runs. It holds the console devices alone; the file systems mount
 * themselves as duneos_vfs_init() reaches them.
 */

#include "duneos/vfs_posix.h"

#include <errno.h>
#include <reent.h>
#include <stdarg.h>

#include "duneos/klog.h"
#include "duneos/vfs_poll.h"
#include "vfs_esp.h"

/* The devices ESP-IDF's console and stdio register with esp_vfs under /dev. They
 * stay esp_vfs's: devfs, mounted at /dev, would otherwise take their paths. The
 * names are the ones fs_perm.c maps to the UART bit. */
static const char *const s_console_points[] = {
    "/dev/console", "/dev/uart", "/dev/usbserjtag", "/dev/secondary", "/dev/cdcacm",
};

static const char *TAG = "duneos/vfs";

static duneos_vfs_t    s_vfs;
static int             s_ready;
static osal_spinlock_t s_build_lock = OSAL_SPINLOCK_INIT;

static void build(void)
{
    osal_critical_enter(&s_build_lock);
    if (!__atomic_load_n(&s_ready, __ATOMIC_ACQUIRE)) {
        duneos_vfs_core_init(&s_vfs);
        for (size_t i = 0; i < sizeof(s_console_points) / sizeof(s_console_points[0]); i++)
            (void)duneos_vfs_mount(&s_vfs.mounts, s_console_points[i],
                                   &duneos_vfs_esp_console_backend, NULL);
        __atomic_store_n(&s_ready, 1, __ATOMIC_RELEASE);
    }
    osal_critical_exit(&s_build_lock);
}

duneos_vfs_t *duneos_vfs_get(void)
{
    if (!__atomic_load_n(&s_ready, __ATOMIC_ACQUIRE)) build();
    return &s_vfs;
}

static inline int ret_int(int rc)
{
    if (rc >= 0) return rc;
    errno = -rc;
    return -1;
}

static inline ssize_t ret_ssize(ssize_t rc)
{
    if (rc >= 0) return rc;
    errno = (int)-rc;
    return -1;
}

static inline off_t ret_off(off_t rc)
{
    if (rc >= 0) return rc;
    errno = (int)-rc;
    return -1;
}

int duneos_vfs_mount_native(const char *path, const duneos_vfs_backend_t *backend, void *ctx)
{
    return duneos_vfs_mount(&duneos_vfs_get()->mounts, path, backend, ctx);
}

int duneos_vfs_task_wake(const void *task)
{
    return duneos_vfs_wake_task(duneos_vfs_get(), task);
}

int duneos_vfs_task_reap(const void *task)
{
    return duneos_vfs_reap_task(duneos_vfs_get(), task);
}

int duneos_vfs_esp_adopt(int handle)
{
    return ret_int(duneos_vfs_adopt(duneos_vfs_get(), &duneos_vfs_esp_backend, NULL, handle));
}

int duneos_vfs_esp_handle(int fd)
{
    return ret_int(duneos_vfs_handle_of(duneos_vfs_get(), fd, &duneos_vfs_esp_backend));
}

/* ---- the exports that need no kernel-side bookkeeping --------------------- */

off_t duneos_lseek(int fd, off_t off, int whence)
{
    return ret_off(duneos_vfs_lseek(duneos_vfs_get(), fd, off, whence));
}

int duneos_fstat(int fd, struct stat *st)
{
    return ret_int(duneos_vfs_fstat(duneos_vfs_get(), fd, st));
}

int duneos_fcntl(int fd, int cmd, ...)
{
    va_list ap;
    va_start(ap, cmd);
    int arg = va_arg(ap, int);
    va_end(ap);
    return ret_int(duneos_vfs_fcntl(duneos_vfs_get(), fd, cmd, arg));
}

int duneos_ioctl(int fd, int cmd, ...)
{
    va_list ap;
    va_start(ap, cmd);
    void *arg = va_arg(ap, void *);
    va_end(ap);
    return ret_int(duneos_vfs_ioctl(duneos_vfs_get(), fd, cmd, arg));
}

int duneos_unlink(const char *path)
{
    return ret_int(duneos_vfs_unlink(duneos_vfs_get(), path));
}

int duneos_rename(const char *from, const char *to)
{
    return ret_int(duneos_vfs_rename(duneos_vfs_get(), from, to));
}

int duneos_mkdir(const char *path, mode_t mode)
{
    return ret_int(duneos_vfs_mkdir(duneos_vfs_get(), path, (int)mode));
}

int duneos_rmdir(const char *path)
{
    return ret_int(duneos_vfs_rmdir(duneos_vfs_get(), path));
}

struct dirent *duneos_readdir(DIR *dir)
{
    return duneos_vfs_readdir(duneos_vfs_get(), dir);
}

/* ---- libc syscall layer (--wrap) ------------------------------------------ */

int __wrap__open_r(struct _reent *r, const char *path, int flags, int mode)
{
    (void)r;
    return ret_int(duneos_vfs_open(duneos_vfs_get(), path, flags, mode));
}

int __wrap__close_r(struct _reent *r, int fd)
{
    (void)r;
    return ret_int(duneos_vfs_close(duneos_vfs_get(), fd));
}

ssize_t __wrap__read_r(struct _reent *r, int fd, void *buf, size_t n)
{
    (void)r;
    return ret_ssize(duneos_vfs_read(duneos_vfs_get(), fd, buf, n));
}

ssize_t __wrap__write_r(struct _reent *r, int fd, const void *buf, size_t n)
{
    (void)r;
    return ret_ssize(duneos_vfs_write(duneos_vfs_get(), fd, buf, n));
}

off_t __wrap__lseek_r(struct _reent *r, int fd, off_t off, int whence)
{
    (void)r;
    return ret_off(duneos_vfs_lseek(duneos_vfs_get(), fd, off, whence));
}

int __wrap__fstat_r(struct _reent *r, int fd, struct stat *st)
{
    (void)r;
    return ret_int(duneos_vfs_fstat(duneos_vfs_get(), fd, st));
}

int __wrap__fcntl_r(struct _reent *r, int fd, int cmd, int arg)
{
    (void)r;
    return ret_int(duneos_vfs_fcntl(duneos_vfs_get(), fd, cmd, arg));
}

int __wrap__stat_r(struct _reent *r, const char *path, struct stat *st)
{
    (void)r;
    return ret_int(duneos_vfs_stat(duneos_vfs_get(), path, st));
}

int __wrap__unlink_r(struct _reent *r, const char *path)
{
    (void)r;
    return ret_int(duneos_vfs_unlink(duneos_vfs_get(), path));
}

int __wrap__rename_r(struct _reent *r, const char *from, const char *to)
{
    (void)r;
    return ret_int(duneos_vfs_rename(duneos_vfs_get(), from, to));
}

int __wrap_mkdir(const char *path, mode_t mode)
{
    return ret_int(duneos_vfs_mkdir(duneos_vfs_get(), path, (int)mode));
}

int __wrap_rmdir(const char *path)
{
    return ret_int(duneos_vfs_rmdir(duneos_vfs_get(), path));
}

DIR *__wrap_opendir(const char *path)
{
    void *dir;
    int rc = duneos_vfs_opendir(duneos_vfs_get(), path, &dir);
    if (rc < 0) {
        errno = -rc;
        return NULL;
    }
    return dir;
}

struct dirent *__wrap_readdir(DIR *dir)
{
    return duneos_vfs_readdir(duneos_vfs_get(), dir);
}

int __wrap_closedir(DIR *dir)
{
    return ret_int(duneos_vfs_closedir(duneos_vfs_get(), dir));
}

int __wrap_ioctl(int fd, int cmd, ...)
{
    va_list ap;
    va_start(ap, cmd);
    void *arg = va_arg(ap, void *);
    va_end(ap);
    return ret_int(duneos_vfs_ioctl(duneos_vfs_get(), fd, cmd, arg));
}

int __wrap_fsync(int fd)
{
    return ret_int(duneos_vfs_fsync(duneos_vfs_get(), fd));
}

int __wrap_select(int nfds, fd_set *r, fd_set *w, fd_set *e, struct timeval *tv)
{
    static int s_full_reported;
    int rc = duneos_vfs_select(duneos_vfs_get(), nfds, r, w, e, tv);
    if (rc == -ENOMEM) {
        if (!__atomic_exchange_n(&s_full_reported, 1, __ATOMIC_RELAXED))
            klog_w(TAG, "select: no free waiter (%d held)", DUNEOS_VFS_WAIT_MAX);
    } else {
        __atomic_store_n(&s_full_reported, 0, __ATOMIC_RELAXED);
    }
    return ret_int(rc);
}

int __wrap_poll(struct pollfd *fds, nfds_t nfds, int timeout)
{
    return duneos_poll(fds, nfds, timeout);
}
