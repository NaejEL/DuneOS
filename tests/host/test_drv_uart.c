/*
 * kernel/duneos_kernel/src/drivers/drv_uart.c — the write of /dev/uart0 inside a kernel
 * section, compiled from the shipped source against a fake HAL and a fake supervisor.
 * A write of 14 KB at 9600 baud lasts about 15 s, the liveness bound: it goes out in
 * pieces, each one progress, with a look at the stop between two.
 */

#include <errno.h>
#include <stdbool.h>
#include <string.h>
#include <sys/types.h>

#include "duneos/hal_uart.h"
#include "tassert.h"

#include "../../kernel/duneos_kernel/src/drivers/drv_uart.c"

/* ---- the fakes ---------------------------------------------------------------- */

static const duneos_dev_driver_t *g_drv;
static bool g_active, g_owned;
static unsigned g_read_dev_calls, g_claims, g_tty_flushes, g_hal_reads;
static unsigned g_pieces;
static size_t   g_biggest;
static size_t   g_sent;
static unsigned g_progress;
static unsigned g_stop_after;      /* pieces after which a stop is pending, 0: never */
static bool     g_overdue_after;
static int      g_fail_at;         /* piece number (1-based) the HAL refuses, 0: none */
static bool     g_stop;
static bool     g_overdue;
static int      g_short_at;        /* piece number (1-based) the HAL takes half of, 0: none */

void klog_write(char level, const char *tag, const char *fmt, ...) { (void)level; (void)tag; (void)fmt; }
void _duneos_driver_record(int prio, duneos_driver_init_fn init, const char *name)
{
    (void)prio; (void)init; (void)name;
}

int duneos_dev_register(const duneos_dev_driver_t *drv)
{
    g_drv = drv;
    return 0;
}

duneos_hal_uart_t *duneos_hal_uart_init(const duneos_hal_uart_config_t *cfg)
{
    static int one;
    (void)cfg;
    return (duneos_hal_uart_t *)&one;
}

void duneos_hal_uart_deinit(duneos_hal_uart_t *h) { (void)h; }
int  duneos_hal_uart_read(duneos_hal_uart_t *h, void *buf, size_t len) { (void)h; (void)buf; (void)len; g_hal_reads++; return 0; }
int  duneos_hal_uart_configure(duneos_hal_uart_t *h, const duneos_hal_uart_line_t *l) { (void)h; (void)l; return 0; }
int  duneos_hal_uart_flush_rx(duneos_hal_uart_t *h) { (void)h; return 0; }
int  duneos_hal_uart_take(duneos_hal_uart_t *h, void *buf, size_t len) { (void)h; (void)buf; (void)len; return 0; }
int  duneos_hal_uart_wait(duneos_hal_uart_t *h, uint32_t ms) { (void)h; (void)ms; return 0; }
static duneos_tty_t g_tty;
duneos_tty_t *duneos_console_tty(void) { return &g_tty; }
bool duneos_tty_dev_active(const duneos_tty_t *t, const void *d) { (void)t; (void)d; return g_active; }
int  duneos_tty_read_dev(duneos_tty_t *t, void *b, size_t n) { (void)t; (void)b; (void)n; g_read_dev_calls++; return 3; }
int  duneos_tty_claim(duneos_tty_t *t, void *d, const duneos_tty_port_ops_t *p, struct termios *o)
{ (void)t; (void)d; (void)p; (void)o; g_claims++; return 0; }
bool duneos_tty_owned(const duneos_tty_t *t, const void *d) { (void)t; (void)d; return g_owned; }
void duneos_tty_flush(duneos_tty_t *t) { (void)t; g_tty_flushes++; }
int  duneos_hal_uart_drain(duneos_hal_uart_t *h, uint32_t t) { (void)h; (void)t; return 0; }

int duneos_hal_uart_write(duneos_hal_uart_t *h, const void *buf, size_t len)
{
    (void)h; (void)buf;
    g_pieces++;
    if (len > g_biggest) g_biggest = len;
    if (g_fail_at && (int)g_pieces == g_fail_at) { errno = EIO; return -1; }
    size_t taken = (g_short_at && (int)g_pieces == g_short_at) ? len / 2 : len;
    g_sent += taken;
    if (g_stop_after && g_pieces >= g_stop_after) g_stop = true;
    if (g_overdue_after && g_pieces >= g_stop_after) g_overdue = true;
    return (int)taken;
}

bool duneos_supervisor_stop_pending(void) { return g_stop; }
bool duneos_supervisor_stop_overdue(void) { return g_overdue; }
void duneos_supervisor_io_progress(void) { g_progress++; }
bool duneos_supervisor_check_user_ptr(const void *p, size_t len) { (void)p; (void)len; return true; }
bool duneos_supervisor_check_app_writable_ptr(const void *p, size_t len) { (void)p; (void)len; return true; }

/* ---- the cases ---------------------------------------------------------------- */

static uint8_t g_data[14000];

static void fresh(void)
{
    g_pieces = 0;
    g_biggest = 0;
    g_sent = 0;
    g_progress = 0;
    g_stop_after = 0;
    g_overdue_after = false;
    g_fail_at = 0;
    g_short_at = 0;
    g_stop = false;
    g_overdue = false;
}

static ssize_t write_all(size_t len)
{
    duneos_devfd_t fd;
    memset(&fd, 0, sizeof(fd));
    fd.drv = g_drv;
    return g_drv->write(&fd, g_data, len);
}

static void test_a_long_write_goes_out_in_pieces_each_one_progress(void)
{
    fresh();
    CHECK_INT(write_all(sizeof(g_data)), (int)sizeof(g_data));
    CHECK_INT(g_sent, sizeof(g_data));
    CHECK(g_biggest <= 256);
    CHECK_INT(g_pieces, (sizeof(g_data) + 255) / 256);
    CHECK_INT(g_progress, g_pieces);
}

static void test_a_stop_ends_the_write_short_between_two_pieces(void)
{
    fresh();
    g_stop_after = 3;
    CHECK_INT(write_all(sizeof(g_data)), 3 * 256);
    CHECK_INT(g_pieces, 3);
}

static void test_the_grace_of_a_delivered_stop_ends_it_too(void)
{
    fresh();
    g_stop_after = 2;
    g_overdue_after = true;
    g_stop = false;
    CHECK_INT(write_all(sizeof(g_data)), 2 * 256);
    CHECK_INT(g_pieces, 2);
}

static void test_a_stop_before_the_first_piece_still_sends_one(void)
{
    fresh();
    g_stop = true;
    CHECK_INT(write_all(sizeof(g_data)), 256);
    CHECK_INT(g_pieces, 1);
}

static void test_a_failed_piece_is_an_error_only_when_nothing_went_out(void)
{
    fresh();
    g_fail_at = 1;
    CHECK_INT(write_all(1000), -1);
    CHECK_INT(errno, EIO);

    fresh();
    g_fail_at = 3;
    CHECK_INT(write_all(1000), 2 * 256);
}

static void test_a_short_piece_ends_the_write(void)
{
    fresh();
    g_short_at = 2;
    CHECK_INT(write_all(1000), 256 + 128);
    CHECK_INT(g_pieces, 2);
}

static void test_the_terminal_is_claimed_only_on_the_console_port(void)
{
    duneos_devfd_t fd;
    memset(&fd, 0, sizeof(fd));
    uart_dev_t other = s_uart0;
    other.cfg.use_as_console = false;
    g_claims = 0;
    fd.drv = &s_uart0.drv;
    CHECK_INT(uart_ioctl_cb(&fd, TIOCSCTTY, NULL), 0);
    CHECK_INT(g_claims, 1);
    fd.drv = &other.drv;
    CHECK_INT(uart_ioctl_cb(&fd, TIOCSCTTY, NULL), -ENOTTY);
    CHECK_INT(g_claims, 1);
}

static void test_a_flush_of_the_owned_port_empties_the_terminal_queue(void)
{
    g_tty_flushes = 0;
    g_owned = true;
    CHECK_INT(uart_flush_rx(&s_uart0), 0);
    CHECK_INT(g_tty_flushes, 1);
    g_owned = false;
    CHECK_INT(uart_flush_rx(&s_uart0), 0);
    CHECK_INT(g_tty_flushes, 1);
}

static void test_a_read_goes_through_the_terminal_only_when_it_is_active(void)
{
    duneos_devfd_t fd;
    memset(&fd, 0, sizeof(fd));
    fd.drv = &s_uart0.drv;
    char b[8];
    g_read_dev_calls = g_hal_reads = 0;
    g_active = true;
    CHECK_INT(g_drv->read(&fd, b, sizeof(b)), 3);
    CHECK_INT(g_read_dev_calls, 1);
    CHECK_INT(g_hal_reads, 0);
    g_active = false;
    (void)g_drv->read(&fd, b, sizeof(b));
    CHECK_INT(g_read_dev_calls, 1);
    CHECK_INT(g_hal_reads, 1);
}

int main(void)
{
    drv_uart_register();
    CHECK(g_drv != NULL);
    test_a_long_write_goes_out_in_pieces_each_one_progress();
    test_a_stop_ends_the_write_short_between_two_pieces();
    test_the_grace_of_a_delivered_stop_ends_it_too();
    test_a_stop_before_the_first_piece_still_sends_one();
    test_a_failed_piece_is_an_error_only_when_nothing_went_out();
    test_a_short_piece_ends_the_write();
    test_the_terminal_is_claimed_only_on_the_console_port();
    test_a_flush_of_the_owned_port_empties_the_terminal_queue();
    test_a_read_goes_through_the_terminal_only_when_it_is_active();
    return t_report("test_drv_uart");
}
