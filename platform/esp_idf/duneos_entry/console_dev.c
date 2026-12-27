/*
 * console_dev.c — the board's console as files (ADR 062), and this SDK's answer to
 * duneos_platform_console_backend() (ADR 065): /dev/console, /dev/uart/<n> for a console on a
 * UART, and the USB Serial/JTAG port. The ports are hal_uart.h's and hal_usj.h's; before one is
 * open the text goes out through the ROM, a character at a time, and nothing is read.
 */
#include "console_dev.h"

#include "duneos/hal_uart.h"
#include "duneos/hal_usj.h"
#include "duneos/osal.h"
#include "duneos/platform.h"
#include "duneos/sys_backend.h"
#include "duneos/tty_jtag.h"

#include "esp_private/startup_internal.h"
#include "esp_rom_serial_output.h"

#include <errno.h>
#include <fcntl.h>
#include <stdbool.h>
#include <string.h>
#include <unistd.h>

/* ---- the ports ------------------------------------------------------------- */

#if CONSOLE_ON_UART
#define ROM_LOCK_MS 1000u

/* Before the port is open, and on a board where nothing opens it. */
static void rom_write(const char *p, size_t n)
{
    static osal_mutex_t lock;
    static osal_spinlock_t making = OSAL_SPINLOCK_INIT;
    if (!lock) {
        osal_mutex_t m = osal_mutex_create();
        osal_critical_enter(&making);
        if (!lock) { lock = m; m = NULL; }
        osal_critical_exit(&making);
        if (m) osal_mutex_destroy(m);
    }
    bool held = lock && (osal_mutex_trylock(lock) == 0 || osal_mutex_lock_timeout(lock, ROM_LOCK_MS) == 0);
    for (size_t i = 0; i < n; i++) esp_rom_output_putc(p[i]);
    if (held) osal_mutex_unlock(lock);
}
#endif

static void usj_write(const char *p, size_t n)
{
    if (duneos_hal_usj_write(p, n) == -ENODEV) duneos_hal_usj_write_closed(p, n);
}

void duneos_sys_console_write(const char *text, size_t n)
{
#if CONSOLE_ON_UART
    if (duneos_hal_uart_console_write(text, n) < 0) rom_write(text, n);
#endif
#if CONSOLE_ON_USJ
    usj_write(text, n);
#endif
    (void)text;
    (void)n;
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

static ssize_t usj_read(char *buf, size_t n, bool nonblock)
{
    if (!duneos_hal_usj_is_open()) return -EAGAIN;
    if (!usj_wait(nonblock ? 0 : UINT32_MAX)) return -EAGAIN;
    int got = duneos_hal_usj_take(buf, n);
    for (int i = 0; i < got; i++)
        if (buf[i] == '\r') buf[i] = '\n';
    return got;
}

/* ---- the files --------------------------------------------------------------- */

typedef enum { FREE, CONSOLE, UART, USJ } kind_t;

static struct {
    int  kind;       /* kind_t */
    int  flags;      /* the access mode and O_NONBLOCK */
} s_file[16];
#define FILES (int)(sizeof(s_file) / sizeof(s_file[0]))

static kind_t kind_of_path(const char *path)
{
    if (!strcmp(path, "/dev/console")) return CONSOLE;
#if CONSOLE_ON_UART
    if (!strncmp(path, "/dev/uart/", 10) && path[10] == '0' + CONFIG_ESP_CONSOLE_UART_NUM && !path[11]) return UART;
#endif
#if CONSOLE_ON_USJ
    if (!strcmp(path, CONSOLE_USJ_PATH)) return USJ;
#endif
    return FREE;
}

static int kind_of(int h)
{
    return h >= 0 && h < FILES ? __atomic_load_n(&s_file[h].kind, __ATOMIC_ACQUIRE) : FREE;
}

/* Reads come from a UART console's own port, or from the USB port when it is the console. */
static bool reads_uart(int kind)
{
    return CONSOLE_ON_UART && (kind == CONSOLE || kind == UART);
}

static bool reads_usj(int kind)
{
#if CONFIG_ESP_CONSOLE_USB_SERIAL_JTAG
    return kind == CONSOLE || kind == USJ;
#else
    return kind == USJ;
#endif
}

static int con_open(void *ctx, const char *path, int flags, int mode)
{
    (void)ctx;
    (void)mode;
    kind_t kind = kind_of_path(path);
    if (kind == FREE) return -ENOENT;
    for (int h = 0; h < FILES; h++) {
        int want = FREE;
        if (!__atomic_compare_exchange_n(&s_file[h].kind, &want, kind, false, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE))
            continue;
        s_file[h].flags = flags & (O_ACCMODE | O_NONBLOCK);
        return h;
    }
    return -EMFILE;
}

static int con_close(void *ctx, int h)
{
    (void)ctx;
    if (kind_of(h) == FREE) return -EBADF;
    __atomic_store_n(&s_file[h].kind, FREE, __ATOMIC_RELEASE);
    return 0;
}

static ssize_t con_read(void *ctx, int h, void *buf, size_t n)
{
    (void)ctx;
    int kind = kind_of(h);
    if (kind == FREE) return -EBADF;
    if (n == 0) return 0;
    bool nonblock = (s_file[h].flags & O_NONBLOCK) != 0;
    if (reads_uart(kind)) {
        int rc = duneos_hal_uart_console_read(buf, n, nonblock);
        return rc >= 0 ? rc : errno == ENODEV ? -EAGAIN : -errno;
    }
    if (reads_usj(kind)) {
        if (kind == USJ) {
            int rc = duneos_tty_jtag_read(buf, n);
            if (rc != -ENXIO) return rc;
        }
        return usj_read(buf, n, nonblock);
    }
    return 0;
}

static ssize_t con_write(void *ctx, int h, const void *buf, size_t n)
{
    (void)ctx;
    switch (kind_of(h)) {
    case FREE: return -EBADF;
    case USJ:  usj_write(buf, n); break;
    default:   duneos_sys_console_write(buf, n); break;
    }
    return (ssize_t)n;
}

static int char_device(struct stat *st)
{
    memset(st, 0, sizeof(*st));
    st->st_mode = S_IFCHR | 0666;
    return 0;
}

static int con_fstat(void *ctx, int h, struct stat *st)
{
    (void)ctx;
    return kind_of(h) == FREE ? -EBADF : char_device(st);
}

static int con_stat(void *ctx, const char *path, struct stat *st)
{
    (void)ctx;
    return kind_of_path(path) == FREE ? -ENOENT : char_device(st);
}

static int con_fcntl(void *ctx, int h, int cmd, int arg)
{
    (void)ctx;
    if (kind_of(h) == FREE) return -EBADF;
    switch (cmd) {
    case F_GETFL: return s_file[h].flags;
    case F_SETFL: s_file[h].flags = (s_file[h].flags & O_ACCMODE) | (arg & O_NONBLOCK); return 0;
    default:      return -EINVAL;
    }
}

static int con_ioctl(void *ctx, int h, int cmd, void *arg)
{
    (void)ctx;
    int kind = kind_of(h);
    if (kind == FREE) return -EBADF;
    int rc = kind == USJ ? duneos_tty_jtag_ioctl(cmd, arg) : -ENXIO;
    return rc == -ENXIO ? -ENOTTY : rc;
}

/* A write returns once the port has taken the bytes. */
static int con_fsync(void *ctx, int h)
{
    (void)ctx;
    return kind_of(h) == FREE ? -EBADF : 0;
}

/* 1 when the port has bytes within `ms`, 0 when not, -errno. */
static int wait_readable(int kind, uint32_t ms)
{
    if (reads_uart(kind)) {
        int up = duneos_hal_uart_console_wait(ms);
        if (up < 0 && errno != ENODEV) return -errno;
        if (up >= 0) return up;
    } else if (reads_usj(kind)) {
        int up = kind == USJ ? duneos_tty_jtag_wait(ms) : -ENXIO;
        if (up != -ENXIO) return up;
        if (duneos_hal_usj_is_open()) return usj_wait(ms);
    } else {
        return 1;       /* no port: an end of file */
    }
    /* Not open yet: nothing will come. */
    osal_delay_ms(ms == UINT32_MAX ? USJ_POLL_MS : ms);
    return 0;
}

/* Always writable; one port to wait for, whatever the number of files on it. */
static int con_select(void *ctx, int nfds, fd_set *r, fd_set *w, fd_set *e, struct timeval *tv)
{
    (void)ctx;
    int ready = 0, port = FREE;
    for (int h = 0; h < nfds; h++) {
        if (w && FD_ISSET(h, w)) ready++;
        if (e) FD_CLR(h, e);
        if (r && FD_ISSET(h, r) && port == FREE) port = kind_of(h);
    }
    uint32_t ms = ready ? 0 : tv ? (uint32_t)(tv->tv_sec * 1000 + tv->tv_usec / 1000) : UINT32_MAX;
    if (port == FREE) {
        if (!ready) osal_delay_ms(ms);
        return ready;
    }
    int up;
    do {
        up = wait_readable(port, ms);
    } while (up == 0 && ms == UINT32_MAX);
    if (up < 0) return up;
    for (int h = 0; h < nfds; h++) {
        if (!FD_ISSET(h, r)) continue;
        if (up && kind_of(h) == port) ready++;
        else FD_CLR(h, r);
    }
    return ready;
}

static const duneos_vfs_backend_t s_console_backend = {
    .name = "console", .whole_path = true,
    .open = con_open, .close = con_close, .read = con_read, .write = con_write, .fstat = con_fstat,
    .fcntl = con_fcntl, .ioctl = con_ioctl, .fsync = con_fsync, .select = con_select, .stat = con_stat,
};

const duneos_vfs_backend_t *duneos_platform_console_backend(void)
{
    return &s_console_backend;
}

/* ---- stdin, stdout, stderr --------------------------------------------------- */

/* Fds 0, 1 and 2, before anything else can take them: the C library's streams are on those
 * numbers, and every task starts with them. */
void duneos_console_stdio_open(void)
{
    (void)open("/dev/console", O_RDONLY);
    (void)open("/dev/console", O_WRONLY);
    (void)open("/dev/console", O_WRONLY);
}

/* Where ESP-IDF opened them. */
ESP_SYSTEM_INIT_FN(duneos_stdio, CORE, BIT(0), 120)
{
    duneos_console_stdio_open();
    return ESP_OK;
}
