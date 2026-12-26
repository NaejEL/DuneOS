#include "duneos/dev_driver.h"
#include "duneos/driver_init.h"
#include "duneos/hal_uart.h"
#include "duneos/klog.h"
#include "duneos/supervisor.h"
#include "duneos/tty.h"
#include "termios_dev.h"
#include "pinmux.h"
#include "board_config.h"

#include <errno.h>
#include <stdint.h>

/* One instance per board UART. The dev_driver_t is the first member so the
 * shared read/write callbacks can recover the instance from fd->drv without
 * per-port callback duplication. */
typedef struct {
    duneos_dev_driver_t      drv;
    duneos_hal_uart_t       *h;
    duneos_hal_uart_config_t cfg;
    struct termios           tio;       /* what the line is set to, until reboot */
    const pinmux_fn_t       *pm;        /* NULL: the port is no group's, taken at boot */
} uart_dev_t;

#ifdef DUNEOS_UART1_SHARED_ID
static bool uart_enter(const uart_dev_t *d) { return !d->pm || pinmux_enter(d->pm); }
static void uart_leave(const uart_dev_t *d) { if (d->pm) pinmux_leave(d->pm); }
#else
static bool uart_enter(const uart_dev_t *d) { (void)d; return true; }
static void uart_leave(const uart_dev_t *d) { (void)d; }
#endif

#define UART_DRAIN_TIMEOUT_MS 500

static ssize_t uart_read_cb(duneos_devfd_t *fd, void *buf, size_t len)
{
    uart_dev_t *d = (uart_dev_t *)fd->drv;
    if (!uart_enter(d)) { errno = EBADF; return -1; }
    duneos_tty_t *tty = duneos_console_tty();
    if (duneos_tty_dev_active(tty, d)) {
        int rc = duneos_tty_read_dev(tty, buf, len);
        if (rc != -ENXIO) {
            uart_leave(d);
            if (rc < 0) { errno = -rc; return -1; }
            return rc;
        }
    }
    ssize_t n = duneos_hal_uart_read(d->h, buf, len);
    uart_leave(d);
    return n;
}

/* The driver's write runs inside a kernel section, and the line empties at its own rate:
 * 14 KB at 9600 baud take about 15 s, the liveness bound. It goes out in pieces, each one
 * progress, with a look at the stop between two; a stop ends the write short, as a
 * signal would. */
#define UART_WRITE_PIECE 256u

static ssize_t uart_write_cb(duneos_devfd_t *fd, const void *buf, size_t len)
{
    uart_dev_t *d = (uart_dev_t *)fd->drv;
    if (!uart_enter(d)) { errno = EBADF; return -1; }
    size_t done = 0;
    ssize_t rc = 0;
    while (done < len) {
        if (done && (duneos_supervisor_stop_pending() || duneos_supervisor_stop_overdue())) break;
        size_t piece = len - done < UART_WRITE_PIECE ? len - done : UART_WRITE_PIECE;
        int n = duneos_hal_uart_write(d->h, (const uint8_t *)buf + done, piece);
        if (n < 0) {
            if (!done) rc = -1;
            break;
        }
        done += (size_t)n;
        duneos_supervisor_io_progress();
        if ((size_t)n < piece) break;
    }
    uart_leave(d);
    return rc < 0 ? rc : (ssize_t)done;
}

static int uart_apply(void *ctx, const duneos_hal_uart_line_t *line)
{
    uart_dev_t *d = ctx;
    return duneos_hal_uart_configure(d->h, line) == 0 ? 0 : -(errno ? errno : EIO);
}

static int uart_flush_rx(void *ctx)
{
    uart_dev_t *d = ctx;
    if (duneos_tty_owned(duneos_console_tty(), d)) duneos_tty_flush(duneos_console_tty());
    return duneos_hal_uart_flush_rx(d->h) == 0 ? 0 : -(errno ? errno : EIO);
}

static int uart_drain(void *ctx)
{
    uart_dev_t *d = ctx;
    return duneos_hal_uart_drain(d->h, UART_DRAIN_TIMEOUT_MS) == 0
        ? 0 : -(errno ? errno : EIO);
}

static const duneos_termios_ops_t s_termios_ops = {
    .apply        = uart_apply,
    .flush_rx     = uart_flush_rx,
    .drain        = uart_drain,
    .arg_readable = duneos_supervisor_check_user_ptr,
    .arg_writable = duneos_supervisor_check_app_writable_ptr,
};

static int tty_take(void *drv, void *buf, size_t n)
{
    return duneos_hal_uart_take(((uart_dev_t *)drv)->h, buf, n);
}

static int tty_wait(void *drv, uint32_t ms)
{
    return duneos_hal_uart_wait(((uart_dev_t *)drv)->h, ms);
}

static int tty_ioctl(void *drv, int cmd, void *arg)
{
    uart_dev_t *d = drv;
    return duneos_termios_ioctl(&d->tio, &s_termios_ops, d, cmd, arg);
}

static void tty_flush(void *drv)
{
    (void)duneos_hal_uart_flush_rx(((uart_dev_t *)drv)->h);
}

static const duneos_tty_port_ops_t s_tty_port = {
    .take = tty_take, .wait = tty_wait, .ioctl = tty_ioctl, .flush = tty_flush,
};

static int uart_ioctl_cb(duneos_devfd_t *fd, int cmd, void *arg)
{
    uart_dev_t *d = (uart_dev_t *)fd->drv;
    if (cmd == TIOCSCTTY)
        return d->cfg.use_as_console ? duneos_tty_claim(duneos_console_tty(), d, &s_tty_port, &d->tio)
                                     : -ENOTTY;
    if (!uart_enter(d)) { errno = EBADF; return -1; }
    int rc = duneos_termios_ioctl(&d->tio, &s_termios_ops, d, cmd, arg);
    uart_leave(d);
    return rc;
}

static int uart_dev_init(uart_dev_t *d)
{
    d->h = duneos_hal_uart_init(&d->cfg);
    if (!d->h) return -1;

    const duneos_hal_uart_line_t line = {
        .baud_rate = d->cfg.baud_rate,
        .data_bits = 8,
        .parity    = DUNEOS_HAL_UART_PARITY_NONE,
        .stop_bits = 1,
        .rts_cts   = false,
    };
    duneos_termios_from_line(&line, &d->tio);
    return 0;
}

#ifdef DUNEOS_UART0_TX_PIN
/* Absent on a board that gives the pins to something else: the CardPuter has
 * no UART0 header and routes GPIO43 to the speaker's word select. */
static int uart0_init(void);
static uart_dev_t s_uart0 = {
    .drv = {
        .name  = "uart0",
        .init  = uart0_init,
        .read  = uart_read_cb,
        .write = uart_write_cb,
        .ioctl = uart_ioctl_cb,
    },
    .cfg = {
        .port           = 0,
        .baud_rate      = DUNEOS_UART0_BAUD,
        .tx_pin         = DUNEOS_UART0_TX_PIN,
        .rx_pin         = DUNEOS_UART0_RX_PIN,
        .rx_buf_size    = 0,   /* use driver default */
        .use_as_console = true,
    },
};
static int uart0_init(void) { return uart_dev_init(&s_uart0); }
#endif

#ifdef DUNEOS_UART1_TX_PIN
/* UART1 is a plain data port (e.g. an external sensor on the CardPuter Grove
 * connector) — never a console candidate, so no stdio byte may ever leak to
 * the wire. */
static int uart1_init(void);
#ifdef DUNEOS_UART1_SHARED_ID
static int uart1_open(duneos_devfd_t *fd, int flags);
static int uart1_close(duneos_devfd_t *fd);
static const pinmux_fn_t s_uart1_pm;
#endif
static uart_dev_t s_uart1 = {
    .drv = {
        .name  = "uart1",
#ifdef DUNEOS_UART1_SHARED_ID
        .open  = uart1_open,
        .close = uart1_close,
#else
        .init  = uart1_init,
#endif
        .read  = uart_read_cb,
        .write = uart_write_cb,
        .ioctl = uart_ioctl_cb,
    },
    .cfg = {
        .port           = 1,
        .baud_rate      = DUNEOS_UART1_BAUD,
        .tx_pin         = DUNEOS_UART1_TX_PIN,
        .rx_pin         = DUNEOS_UART1_RX_PIN,
        .rx_buf_size    = 0,
        .use_as_console = false,
    },
#ifdef DUNEOS_UART1_SHARED_ID
    .pm = &s_uart1_pm,
#endif
};
static int uart1_init(void) { return uart_dev_init(&s_uart1); }

#ifdef DUNEOS_UART1_SHARED_ID
static void uart1_deinit(void)
{
    duneos_hal_uart_deinit(s_uart1.h);
    s_uart1.h = NULL;
}

static const int8_t k_uart1_pins[] = { DUNEOS_UART1_TX_PIN, DUNEOS_UART1_RX_PIN };
static const pinmux_fn_t s_uart1_pm = {
    .node       = "uart1",
    .group      = DUNEOS_UART1_SHARED_ID,
    .observable = false,
    .npins      = sizeof(k_uart1_pins),
    .pins       = k_uart1_pins,
    .hw_init    = uart1_init,
    .hw_deinit  = uart1_deinit,
};

static int uart1_open(duneos_devfd_t *fd, int flags)
{
    (void)fd; (void)flags;
    return pinmux_open(&s_uart1_pm);
}

static int uart1_close(duneos_devfd_t *fd)
{
    (void)fd;
    pinmux_close(&s_uart1_pm);
    return 0;
}
#endif

#ifdef CONFIG_DUNEOS_USB_COMMISSION
int drv_uart1_loop_proof(void)
{
    if (!uart_enter(&s_uart1)) return -1;
    int rc = duneos_hal_uart_loop_proof(s_uart1.h, 256);
    uart_leave(&s_uart1);
    return rc;
}
#endif
#endif

void drv_uart_register(void)
{
#ifdef DUNEOS_UART0_TX_PIN
    duneos_dev_register(&s_uart0.drv);
#endif
#ifdef DUNEOS_UART1_TX_PIN
    duneos_dev_register(&s_uart1.drv);
#endif
}

DUNEOS_DRIVER_REGISTER(5, drv_uart_register);
