#pragma once

#include <dirent.h>
#include <sys/select.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <reent.h>
#include <stdarg.h>

#include "duneos/platform.h"
#include "sdkconfig.h"

/* The libc originals the kernel's --wrap links keep reachable (kernel component
 * CMakeLists.txt, vfs/vfs_posix.c). Private to the passthrough in vfs_esp.c. */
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

/* ESP-IDF's /dev/console ends on the USB Serial/JTAG port: the board's console, or the secondary
 * one beside no other. */
#if CONFIG_ESP_CONSOLE_USB_SERIAL_JTAG || \
    (CONFIG_ESP_CONSOLE_NONE && CONFIG_ESP_CONSOLE_SECONDARY_USB_SERIAL_JTAG)
#define DUNEOS_CONSOLE_IS_USJ 1
#else
#define DUNEOS_CONSOLE_IS_USJ 0
#endif
