/*
 * What PicoLibc and the kernel take from the system: errno per task, the allocator, and the file calls,
 * which go to the functions vfs_posix.c defines for the link of an SDK that has its own.
 */
#include <errno.h>
#include <dirent.h>
#include <fcntl.h>
#include "duneos/poll.h"
#include <stdarg.h>
#include <stdlib.h>
#include <sys/ioctl.h>
#include <sys/select.h>
#include <sys/stat.h>
#include <unistd.h>

#include "duneos/osal.h"

int *__errno(void)
{
    static int s_none;
    osal_task_local_t *l = osal_task_local(osal_task_current());
    return l ? &l->err : &s_none;
}

static void *or_enomem(void *p, size_t size)
{
    if (!p && size) errno = ENOMEM;
    return p;
}

void *malloc(size_t n)              { return or_enomem(osal_mem_alloc(n, OSAL_MEM_ANY), n); }
void *calloc(size_t n, size_t size) { return or_enomem(osal_mem_calloc(n, size, OSAL_MEM_ANY), n && size); }
void *realloc(void *p, size_t n)    { return or_enomem(osal_mem_realloc(p, n, OSAL_MEM_ANY), n); }
void  free(void *p)                 { osal_mem_free(p); }

struct _reent;
int            __wrap__open_r(struct _reent *, const char *, int, int);
int            __wrap__close_r(struct _reent *, int);
ssize_t        __wrap__read_r(struct _reent *, int, void *, size_t);
ssize_t        __wrap__write_r(struct _reent *, int, const void *, size_t);
off_t          __wrap__lseek_r(struct _reent *, int, off_t, int);
int            __wrap__fstat_r(struct _reent *, int, struct stat *);
int            __wrap__fcntl_r(struct _reent *, int, int, int);
int            __wrap__stat_r(struct _reent *, const char *, struct stat *);
int            __wrap__unlink_r(struct _reent *, const char *);
int            __wrap__rename_r(struct _reent *, const char *, const char *);
int            __wrap_mkdir(const char *, mode_t);
int            __wrap_rmdir(const char *);
DIR           *__wrap_opendir(const char *);
struct dirent *__wrap_readdir(DIR *);
int            __wrap_closedir(DIR *);
int            __wrap_ioctl(int, int, ...);
int            __wrap_fsync(int);
int            __wrap_select(int, fd_set *, fd_set *, fd_set *, struct timeval *);
int            __wrap_poll(struct pollfd *, nfds_t, int);

int open(const char *path, int flags, ...)
{
    va_list ap;
    va_start(ap, flags);
    int mode = flags & O_CREAT ? va_arg(ap, int) : 0;
    va_end(ap);
    return __wrap__open_r(NULL, path, flags, mode);
}

int fcntl(int fd, int cmd, ...)
{
    va_list ap;
    va_start(ap, cmd);
    int arg = va_arg(ap, int);
    va_end(ap);
    return __wrap__fcntl_r(NULL, fd, cmd, arg);
}

int ioctl(int fd, int cmd, ...)
{
    va_list ap;
    va_start(ap, cmd);
    void *arg = va_arg(ap, void *);
    va_end(ap);
    return __wrap_ioctl(fd, cmd, arg);
}

int     close(int fd)                                { return __wrap__close_r(NULL, fd); }
ssize_t read(int fd, void *buf, size_t n)            { return __wrap__read_r(NULL, fd, buf, n); }
ssize_t write(int fd, const void *buf, size_t n)     { return __wrap__write_r(NULL, fd, buf, n); }
off_t   lseek(int fd, off_t off, int whence)         { return __wrap__lseek_r(NULL, fd, off, whence); }
int     fstat(int fd, struct stat *st)               { return __wrap__fstat_r(NULL, fd, st); }
int     stat(const char *restrict path, struct stat *restrict st) { return __wrap__stat_r(NULL, path, st); }
int     unlink(const char *path)                     { return __wrap__unlink_r(NULL, path); }
int     rename(const char *from, const char *to)     { return __wrap__rename_r(NULL, from, to); }
int     mkdir(const char *path, mode_t mode)         { return __wrap_mkdir(path, mode); }
int     rmdir(const char *path)                      { return __wrap_rmdir(path); }
int     fsync(int fd)                                { return __wrap_fsync(fd); }
DIR    *opendir(const char *path)                    { return __wrap_opendir(path); }
struct dirent *readdir(DIR *dir)                     { return __wrap_readdir(dir); }
int     closedir(DIR *dir)                           { return __wrap_closedir(dir); }
int     poll(struct pollfd *fds, nfds_t n, int ms)   { return __wrap_poll(fds, n, ms); }

int select(int n, fd_set *restrict r, fd_set *restrict w, fd_set *restrict e, struct timeval *restrict tv)
{
    return __wrap_select(n, r, w, e, tv);
}
