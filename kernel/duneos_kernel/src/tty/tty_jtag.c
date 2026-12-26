#include "duneos/tty_jtag.h"

#include "duneos/platform.h"
#include "duneos/supervisor.h"
#include "duneos/tty.h"
#include "../drivers/termios_dev.h"

#include <errno.h>

/* One byte read ahead by a wait, which cannot look at the port without taking from it. */
static int16_t         s_held = -1;
static osal_spinlock_t s_held_lock = OSAL_SPINLOCK_INIT;
static struct termios  s_tio;
static char            s_id;    /* the identity of this port for the terminal's owner */

/* Both calls are short, never wait, and run inside the terminal's own spinlock or without it. */
static int jtag_take(void *drv, void *buf, size_t n)
{
    (void)drv;
    uint8_t *out = buf;
    size_t   k = 0;

    osal_critical_enter(&s_held_lock);
    if (s_held >= 0 && n) {
        out[k++] = (uint8_t)s_held;
        s_held = -1;
    }
    if (k < n) k += (size_t)duneos_platform_jtag_take(out + k, n - k);
    osal_critical_exit(&s_held_lock);
    return (int)k;
}

static void hold_one(void)
{
    osal_critical_enter(&s_held_lock);
    if (s_held < 0) {
        uint8_t c;
        if (duneos_platform_jtag_take(&c, 1) == 1) s_held = c;
    }
    osal_critical_exit(&s_held_lock);
}

/* The port has no interrupt to give, so a wait looks at it every few milliseconds. Nothing is
 * held while it sleeps: a task deleted here leaves nothing behind. */
#define JTAG_POLL_MS 5

static int jtag_wait(void *drv, uint32_t ms)
{
    (void)drv;
    uint32_t start = osal_uptime_ms();
    for (;;) {
        hold_one();
        if (s_held >= 0) return 1;
        uint32_t spent = osal_uptime_ms() - start;
        if (spent >= ms) return 0;
        osal_delay_ms(ms - spent < JTAG_POLL_MS ? ms - spent : JTAG_POLL_MS);
    }
}

static int jtag_flush_rx(void *ctx)
{
    (void)ctx;
    uint8_t scrap[16];
    osal_critical_enter(&s_held_lock);
    s_held = -1;
    while (duneos_platform_jtag_take(scrap, sizeof(scrap)) > 0) {}
    osal_critical_exit(&s_held_lock);
    duneos_tty_flush(duneos_console_tty());
    return 0;
}

static const duneos_termios_ops_t s_termios_ops = {
    .flush_rx     = jtag_flush_rx,
    .arg_readable = duneos_supervisor_check_user_ptr,
    .arg_writable = duneos_supervisor_check_app_writable_ptr,
};

static int jtag_ioctl(void *drv, int cmd, void *arg)
{
    (void)drv;
    return duneos_termios_ioctl(&s_tio, &s_termios_ops, NULL, cmd, arg);
}

static void jtag_flush(void *drv)
{
    (void)drv;
    jtag_flush_rx(NULL);
}

static const duneos_tty_port_ops_t s_port = {
    .take = jtag_take, .wait = jtag_wait, .ioctl = jtag_ioctl, .flush = jtag_flush,
};

int duneos_tty_jtag_ioctl(int cmd, void *arg)
{
    if (!s_tio.c_cflag) {
        const duneos_hal_uart_line_t line = { .baud_rate = 115200, .data_bits = 8,
                                              .parity = DUNEOS_HAL_UART_PARITY_NONE,
                                              .stop_bits = 1 };
        duneos_termios_from_line(&line, &s_tio);
    }
    if (cmd == TIOCSCTTY) return duneos_tty_claim(duneos_console_tty(), &s_id, &s_port, &s_tio);
    if (!duneos_tty_owned(duneos_console_tty(), &s_id)) return -ENXIO;
    return jtag_ioctl(NULL, cmd, arg);
}

int duneos_tty_jtag_read(void *buf, size_t n)
{
    duneos_tty_t *t = duneos_console_tty();
    if (!duneos_tty_owned(t, &s_id)) return -ENXIO;
    for (;;) {
        int rc = duneos_tty_read_dev(t, buf, n);
        if (rc != 0) return rc;
        if (t->host->stop_pending()) return -EINTR;
    }
}

int duneos_tty_jtag_wait(uint32_t ms)
{
    duneos_tty_t *t = duneos_console_tty();
    if (!duneos_tty_owned(t, &s_id)) return -ENXIO;
    if (duneos_tty_dev_active(t, &s_id) && n_tty_len(&t->line) > 0) return 1;
    return jtag_wait(NULL, ms);
}
