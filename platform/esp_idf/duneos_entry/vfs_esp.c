/*
 * The esp_vfs passthrough backend (ADR 062): it serves the ESP-IDF console
 * devices alone, the last thing registered with esp_vfs, and is this SDK's answer to
 * duneos_platform_console_backend() (ADR 065). It hands the call to esp_vfs
 * unchanged, through the __real_ names the --wrap links give the original libc
 * symbols, so it depends on no esp_vfs internals. What it returns as a handle is the
 * esp_vfs fd, private to the native fd table.
 */

#include "vfs_esp.h"

#include <errno.h>
#include <fcntl.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "sdkconfig.h"
#include "duneos/hal_uart.h"
#include "duneos/hal_usj.h"
#include "duneos/tty_jtag.h"
#include <reent.h>
#include <stdarg.h>

/* A failed esp_vfs call set errno. A result below zero must stay below zero. */
static int fail(void)
{
    int e = errno;
    return e > 0 ? -e : -EIO;
}

#if CONFIG_ESP_CONSOLE_UART_NUM >= 0
/* The esp_vfs handles of the console UART file. They are served by hal_uart.c's ring and writer
 * (ADR 085, LL-6) once its console port is open, never through ESP-IDF's register path, which
 * would read the FIFO under the HAL's interrupt and cut a line a log write is sending. */
#define CONSOLE_HANDLES 8
static int s_console_handle[CONSOLE_HANDLES];   /* handle + 1, 0 = free */

static bool is_console_path(const char *path)
{
    if (!strcmp(path, "/dev/console"))
        return true;
    return !strncmp(path, "/dev/uart/", 10) && atoi(path + 10) == CONFIG_ESP_CONSOLE_UART_NUM;
}

static bool console_track(int handle)
{
    for (int i = 0; i < CONSOLE_HANDLES; i++) {
        int want = 0;
        if (__atomic_compare_exchange_n(&s_console_handle[i], &want, handle + 1, false,
                                        __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE))
            return true;
    }
    return false;
}

static bool is_console_handle(int handle)
{
    for (int i = 0; i < CONSOLE_HANDLES; i++)
        if (__atomic_load_n(&s_console_handle[i], __ATOMIC_ACQUIRE) == handle + 1)
            return true;
    return false;
}

static void console_untrack(int handle)
{
    for (int i = 0; i < CONSOLE_HANDLES; i++) {
        int want = handle + 1;
        __atomic_compare_exchange_n(&s_console_handle[i], &want, 0, false,
                                    __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE);
    }
}
#else
#define is_console_path(path)    false
#define console_track(handle)    false
#define is_console_handle(h)     false
#define console_untrack(handle)  ((void)(handle))
#endif

/* The handles of the USB Serial/JTAG console files. Once the kernel opened that port they are
 * served by hal_usj.c, and their reads by the terminal of the shell that claimed it (ADR 087), if
 * one did; before that, by ESP-IDF's file, which has no driver and polls the port. A ninth open
 * is not tracked and writes past the port's lock. */
#define JTAG_HANDLES 8
static int s_jtag_handle[JTAG_HANDLES];      /* handle + 1, 0 = free */
static int s_usj_console[JTAG_HANDLES];      /* /dev/console, when it ends on this port: writes only */

static bool is_jtag_path(const char *path)
{
    return !strcmp(path, "/dev/usbserjtag") || !strcmp(path, "/dev/secondary");
}

static void handle_track(int *table, int handle)
{
    for (int i = 0; i < JTAG_HANDLES; i++) {
        int want = 0;
        if (__atomic_compare_exchange_n(&table[i], &want, handle + 1, false,
                                        __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE))
            return;
    }
}

static bool handle_tracked(const int *table, int handle)
{
    for (int i = 0; i < JTAG_HANDLES; i++)
        if (__atomic_load_n(&table[i], __ATOMIC_ACQUIRE) == handle + 1)
            return true;
    return false;
}

static void handle_untrack(int *table, int handle)
{
    for (int i = 0; i < JTAG_HANDLES; i++) {
        int want = handle + 1;
        __atomic_compare_exchange_n(&table[i], &want, 0, false,
                                    __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE);
    }
}

static bool is_jtag_handle(int handle)
{
    return handle_tracked(s_jtag_handle, handle);
}

/* The port with no shell on it: looked at every few milliseconds, nothing held meanwhile. */
#define USJ_POLL_MS 5u

static bool usj_wait(uint32_t ms)
{
    for (uint32_t spent = 0; !duneos_hal_usj_readable(); spent += USJ_POLL_MS) {
        if (spent >= ms) return false;
        usleep(USJ_POLL_MS * 1000u);
    }
    return true;
}

static ssize_t usj_read(int handle, char *buf, size_t n)
{
    bool nonblock = (__real__fcntl_r(__getreent(), handle, F_GETFL, 0) & O_NONBLOCK) != 0;
    if (!n) return 0;
    if (!usj_wait(nonblock ? 0 : UINT32_MAX)) return -EAGAIN;
    int got = duneos_hal_usj_take(buf, n);
    for (int i = 0; i < got; i++)
        if (buf[i] == '\r') buf[i] = '\n';
    return got;
}

static int pt_open(void *ctx, const char *path, int flags, int mode)
{
    (void)ctx;
    int h = __real__open_r(__getreent(), path, flags, mode);
    if (h >= 0 && is_console_path(path) && !console_track(h)) {
        (void)__real__close_r(__getreent(), h);
        return -EMFILE;
    }
    if (h >= 0 && is_jtag_path(path)) handle_track(s_jtag_handle, h);
    if (h >= 0 && DUNEOS_CONSOLE_IS_USJ && !strcmp(path, "/dev/console")) handle_track(s_usj_console, h);
    return h < 0 ? fail() : h;
}

static int pt_close(void *ctx, int handle)
{
    (void)ctx;
    console_untrack(handle);
    handle_untrack(s_jtag_handle, handle);
    handle_untrack(s_usj_console, handle);
    int rc = __real__close_r(__getreent(), handle);
    return rc < 0 ? fail() : rc;
}

static ssize_t pt_read(void *ctx, int handle, void *buf, size_t n)
{
    (void)ctx;
#if CONFIG_ESP_CONSOLE_UART_NUM >= 0
    if (is_console_handle(handle)) {
        bool nonblock = (__real__fcntl_r(__getreent(), handle, F_GETFL, 0) & O_NONBLOCK) != 0;
        int rc = duneos_hal_uart_console_read(buf, n, nonblock);
        if (rc >= 0)
            return rc;
        if (errno != ENODEV)
            return fail();
    }
#endif
    if (is_jtag_handle(handle)) {
        int rc = duneos_tty_jtag_read(buf, n);
        if (rc != -ENXIO)
            return rc;
        if (duneos_hal_usj_is_open())
            return usj_read(handle, buf, n);
    }
    ssize_t rc = __real__read_r(__getreent(), handle, buf, n);
    return rc < 0 ? fail() : rc;
}

static ssize_t pt_write(void *ctx, int handle, const void *buf, size_t n)
{
    (void)ctx;
#if CONFIG_ESP_CONSOLE_UART_NUM >= 0
    if (is_console_handle(handle)) {
        int rc = duneos_hal_uart_console_write(buf, n);
        if (rc >= 0)
            return rc;
    }
#endif
    if (is_jtag_handle(handle) || handle_tracked(s_usj_console, handle)) {
        int rc = duneos_hal_usj_write(buf, n);
        if (rc != -ENODEV)
            return rc;
    }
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
    if (is_jtag_handle(handle)) {
        int rc = duneos_tty_jtag_ioctl(cmd, arg);
        if (rc != -ENXIO)
            return rc;
    }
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
#if CONFIG_ESP_CONSOLE_UART_NUM >= 0
    /* A wait on the console's receive side is a wait on the HAL's ring: ESP-IDF's select
     * needs its own driver, which is no longer installed. Such a set holds console files only. */
    if (r) {
        bool console = false;
        for (int fd = 0; fd < nfds && !console; fd++)
            console = FD_ISSET(fd, r) && is_console_handle(fd);
        if (console) {
            bool write_ready = false;
            for (int fd = 0; w && fd < nfds && !write_ready; fd++)
                write_ready = FD_ISSET(fd, w);
            /* The console is always writable: a ready write end means the answer is due now. */
            uint32_t ms = write_ready ? 0
                        : tv ? (uint32_t)(tv->tv_sec * 1000 + tv->tv_usec / 1000) : UINT32_MAX;
            int up = duneos_hal_uart_console_wait(ms);
            if (up < 0 && errno != ENODEV)
                return fail();
            if (up >= 0) {
                int ready = 0;
                for (int fd = 0; fd < nfds; fd++) {
                    if (FD_ISSET(fd, r) && !(up && is_console_handle(fd)))
                        FD_CLR(fd, r);
                    else if (FD_ISSET(fd, r))
                        ready++;
                    if (w && FD_ISSET(fd, w))
                        ready++;
                    if (e)
                        FD_CLR(fd, e);
                }
                return ready;
            }
        }
    }
#endif
    if (r) {
        for (int fd = 0; fd < nfds; fd++) {
            if (!FD_ISSET(fd, r) || !is_jtag_handle(fd)) continue;
            uint32_t ms = tv ? (uint32_t)(tv->tv_sec * 1000 + tv->tv_usec / 1000) : UINT32_MAX;
            int up = duneos_tty_jtag_wait(w ? 0 : ms);
            if (up == -ENXIO && duneos_hal_usj_is_open()) up = usj_wait(w ? 0 : ms);
            if (up < 0) break;
            int ready = 0;
            for (int i = 0; i < nfds; i++) {
                if (FD_ISSET(i, r) && !(up && i == fd)) FD_CLR(i, r);
                else if (FD_ISSET(i, r)) ready++;
                if (w && FD_ISSET(i, w)) ready++;
                if (e) FD_CLR(i, e);
            }
            return ready;
        }
    }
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

/* esp_vfs keys its console devices on their full path ("/dev/uart/0"), so the
 * passthrough mounted at each of them hands that path on whole. */
static const duneos_vfs_backend_t s_console_backend = {
    .name       = "esp_vfs console",
    .whole_path = true,
    ESP_BACKEND_OPS,
};

const duneos_vfs_backend_t *duneos_platform_console_backend(void)
{
    return &s_console_backend;
}
