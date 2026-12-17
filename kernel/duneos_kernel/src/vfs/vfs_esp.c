/*
 * The esp_vfs passthrough backend (ADR 062, stage S1).
 *
 * Every existing filesystem (LittleFS, FatFS, tmpfs, devfs, the IDF console) is
 * still registered with esp_vfs; this backend hands the call to it unchanged. It
 * reaches esp_vfs through the __real_ names the --wrap links give the original
 * libc symbols, so it depends on no esp_vfs internals. What it returns as a
 * handle is the esp_vfs fd, private to the native fd table.
 */

#include "vfs_esp.h"

#include <errno.h>
#include <reent.h>
#include <stdarg.h>

extern int     __real__open_r(struct _reent *r, const char *path, int flags, int mode);
extern int     __real__close_r(struct _reent *r, int fd);
extern ssize_t __real__read_r(struct _reent *r, int fd, void *buf, size_t n);
extern ssize_t __real__write_r(struct _reent *r, int fd, const void *buf, size_t n);
extern off_t   __real__lseek_r(struct _reent *r, int fd, off_t off, int whence);
extern int     __real__fstat_r(struct _reent *r, int fd, struct stat *st);
extern int     __real__fcntl_r(struct _reent *r, int fd, int cmd, int arg);
extern int     __real__stat_r(struct _reent *r, const char *path, struct stat *st);
extern int     __real__unlink_r(struct _reent *r, const char *path);
extern int     __real__rename_r(struct _reent *r, const char *from, const char *to);
extern int     __real_mkdir(const char *path, mode_t mode);
extern int     __real_rmdir(const char *path);
extern DIR    *__real_opendir(const char *path);
extern struct dirent *__real_readdir(DIR *dir);
extern int     __real_closedir(DIR *dir);
extern int     __real_ioctl(int fd, int cmd, ...);
extern int     __real_fsync(int fd);
extern int     __real_select(int nfds, fd_set *r, fd_set *w, fd_set *e, struct timeval *tv);

/* A failed esp_vfs call set errno. A result below zero must stay below zero. */
static int fail(void)
{
    int e = errno;
    return e > 0 ? -e : -EIO;
}

static int pt_open(void *ctx, const char *path, int flags, int mode)
{
    (void)ctx;
    int h = __real__open_r(__getreent(), path, flags, mode);
    return h < 0 ? fail() : h;
}

static int pt_close(void *ctx, int handle)
{
    (void)ctx;
    int rc = __real__close_r(__getreent(), handle);
    return rc < 0 ? fail() : rc;
}

static ssize_t pt_read(void *ctx, int handle, void *buf, size_t n)
{
    (void)ctx;
    ssize_t rc = __real__read_r(__getreent(), handle, buf, n);
    return rc < 0 ? fail() : rc;
}

static ssize_t pt_write(void *ctx, int handle, const void *buf, size_t n)
{
    (void)ctx;
    ssize_t rc = __real__write_r(__getreent(), handle, buf, n);
    return rc < 0 ? fail() : rc;
}

static off_t pt_lseek(void *ctx, int handle, off_t off, int whence)
{
    (void)ctx;
    off_t rc = __real__lseek_r(__getreent(), handle, off, whence);
    return rc < 0 ? fail() : rc;
}

static int pt_fstat(void *ctx, int handle, struct stat *st)
{
    (void)ctx;
    int rc = __real__fstat_r(__getreent(), handle, st);
    return rc < 0 ? fail() : rc;
}

static int pt_fcntl(void *ctx, int handle, int cmd, int arg)
{
    (void)ctx;
    int rc = __real__fcntl_r(__getreent(), handle, cmd, arg);
    return rc < 0 ? fail() : rc;
}

static int pt_ioctl(void *ctx, int handle, int cmd, void *arg)
{
    (void)ctx;
    int rc = __real_ioctl(handle, cmd, arg);
    return rc < 0 ? fail() : rc;
}

static int pt_fsync(void *ctx, int handle)
{
    (void)ctx;
    int rc = __real_fsync(handle);
    return rc < 0 ? fail() : rc;
}

static int pt_select(void *ctx, int nfds, fd_set *r, fd_set *w, fd_set *e,
                     struct timeval *tv)
{
    (void)ctx;
    int rc = __real_select(nfds, r, w, e, tv);
    return rc < 0 ? fail() : rc;
}

static int pt_stat(void *ctx, const char *path, struct stat *st)
{
    (void)ctx;
    int rc = __real__stat_r(__getreent(), path, st);
    return rc < 0 ? fail() : rc;
}

static int pt_unlink(void *ctx, const char *path)
{
    (void)ctx;
    int rc = __real__unlink_r(__getreent(), path);
    return rc < 0 ? fail() : rc;
}

static int pt_rename(void *ctx, const char *from, const char *to)
{
    (void)ctx;
    int rc = __real__rename_r(__getreent(), from, to);
    return rc < 0 ? fail() : rc;
}

static int pt_mkdir(void *ctx, const char *path, int mode)
{
    (void)ctx;
    int rc = __real_mkdir(path, (mode_t)mode);
    return rc < 0 ? fail() : rc;
}

static int pt_rmdir(void *ctx, const char *path)
{
    (void)ctx;
    int rc = __real_rmdir(path);
    return rc < 0 ? fail() : rc;
}

static void *pt_opendir(void *ctx, const char *path, int *err)
{
    (void)ctx;
    DIR *d = __real_opendir(path);
    if (!d) *err = errno;
    return d;
}

static struct dirent *pt_readdir(void *ctx, void *dir)
{
    (void)ctx;
    return __real_readdir((DIR *)dir);
}

static int pt_closedir(void *ctx, void *dir)
{
    (void)ctx;
    int rc = __real_closedir((DIR *)dir);
    return rc < 0 ? fail() : rc;
}

#define ESP_BACKEND_OPS                                                       \
    .open     = pt_open,     .close  = pt_close,  .read   = pt_read,           \
    .write    = pt_write,    .lseek  = pt_lseek,  .fstat  = pt_fstat,          \
    .fcntl    = pt_fcntl,    .ioctl  = pt_ioctl,  .fsync  = pt_fsync,          \
    .select   = pt_select,   .stat   = pt_stat,   .unlink = pt_unlink,         \
    .rename   = pt_rename,   .mkdir  = pt_mkdir,  .rmdir  = pt_rmdir,          \
    .opendir  = pt_opendir,  .readdir = pt_readdir, .closedir = pt_closedir

const duneos_vfs_backend_t duneos_vfs_esp_backend = {
    .name = "esp_vfs",
    ESP_BACKEND_OPS,
};

/* esp_vfs keys its console devices on their full path ("/dev/uart/0"), so the
 * passthrough mounted at each of them hands that path on whole. */
const duneos_vfs_backend_t duneos_vfs_esp_console_backend = {
    .name       = "esp_vfs console",
    .whole_path = true,
    ESP_BACKEND_OPS,
};
