/*
 * HAL-LL-01 LL-6: arch/xtensa_esp32s3/hal/hal_uart.c as shipped, compiled against a register-level
 * model of the UART block (stubs_uart_ll/hal/uart_ll.h) and the host OSAL. The cases are the ways
 * into the board: the console taken over while it prints, a baud change and back with bytes in
 * flight, a break, a flood nobody reads, bytes left by a reset in the middle, two readers, two
 * writers, a stuck transmitter, and the bounds in time.
 *
 * The Makefile compiles a copy of the shipped file (so its quoted include of ll_idf.h finds the
 * stand-in, not the real one); tools/dbt/tests/test_hal_ll_uart_mutations.py compiles mutated
 * copies of the same file and requires this test to fail on each.
 */
#include <errno.h>
#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include <signal.h>
#include <time.h>
#include <unistd.h>



#include "tassert.h"

/* Every semaphore the driver frees is checked against the tasks that are inside a console call
 * (the driver's own count of them): a task still asleep on it when it goes is a use after free. */
#define osal_sem_destroy host_sem_destroy
#define osal_sem_take host_sem_take
#include "hal_uart_under_test.c"
#undef osal_sem_destroy
#undef osal_sem_take

static int g_destroy_with_callers;
static int g_sleepers;

void osal_sem_destroy(osal_sem_t sem);
int osal_sem_take(osal_sem_t sem, uint32_t timeout_ms);

/* A task is asleep on a semaphore between the two counts: a test that must put a byte in front of
 * a sleeping reader waits for this, not for a time. */
int host_sem_take(osal_sem_t sem, uint32_t timeout_ms)
{
    if (!timeout_ms)
        return osal_sem_take(sem, 0);
    __atomic_add_fetch(&g_sleepers, 1, __ATOMIC_ACQ_REL);
    int r = osal_sem_take(sem, timeout_ms);
    __atomic_sub_fetch(&g_sleepers, 1, __ATOMIC_ACQ_REL);
    return r;
}

void host_sem_destroy(osal_sem_t sem)
{
    if (__atomic_load_n(&s_console_users, __ATOMIC_ACQUIRE) != 0)
        g_destroy_with_callers++;
    osal_sem_destroy(sem);
}

uart_dev_t g_uart[3] = { { .m = PTHREAD_MUTEX_INITIALIZER }, { .m = PTHREAD_MUTEX_INITIALIZER },
                         { .m = PTHREAD_MUTEX_INITIALIZER } };
unsigned g_periph_atomic, g_clk_enable, g_clk_disable, g_gpio_route_out, g_gpio_release,
         g_iomux_out, g_iomux_in, g_matrix_in, g_reserve, g_rom_delay_calls, g_const_one_connects,
         g_gpio_output_disable, g_gpio_func_sel;
int g_atomic_depth;
bool g_intr_fail;

/* The ESP32-P4's pad calls also write a USB controller's bits on GPIO24 to 27 (see hal/gpio_ll.h of
 * the stub); with the PHYs swapped duneos_hal_usb_pin_shared() is true on those pads. */
unsigned g_usb_bit_writes;
io_mux_dev_t g_io_mux;
static int g_phys_swapped;
bool duneos_hal_usb_pin_shared(int g) { return g_phys_swapped && g >= 24 && g <= 27; }
esp_err_t gpio_iomux_output(gpio_num_t gpio, int func) { (void)func; g_iomux_out++; usb_bit_model((uint32_t)gpio); return 0; }
esp_err_t gpio_iomux_input(gpio_num_t gpio, int func, uint32_t sig) { (void)func; (void)sig; g_iomux_in++; usb_bit_model((uint32_t)gpio); return 0; }
esp_err_t gpio_matrix_input(gpio_num_t gpio, uint32_t sig, bool inv) { (void)gpio; (void)sig; (void)inv; g_matrix_in++; return 0; }
esp_err_t gpio_matrix_output(gpio_num_t gpio, uint32_t sig, bool inv, bool oen_inv) { (void)sig; (void)inv; (void)oen_inv; usb_bit_model((uint32_t)gpio); return 0; }

void klog_write(char level, const char *tag, const char *fmt, ...)
{
    (void)level; (void)tag; (void)fmt;
}

static void usleep(unsigned us)
{
    struct timespec ts = { us / 1000000u, (long)(us % 1000000u) * 1000L };
    nanosleep(&ts, NULL);
}

/* ---- the interrupt controller and the wire: one thread, as the hardware is one agent ---- */

static pthread_mutex_t g_intr_m = PTHREAD_MUTEX_INITIALIZER;
static bool g_hw_run = true;

esp_err_t ll_intr_alloc(int source, int flags, intr_handler_t handler, void *arg, intr_handle_t *ret)
{
    (void)flags;
    if (g_intr_fail)
        return ESP_FAIL;
    static struct uart_intr_handle slots[3];
    int port = source - 27;
    uart_dev_t *u = &g_uart[port];
    pthread_mutex_lock(&g_intr_m);
    slots[port] = (struct uart_intr_handle){ handler, arg, source };
    u->isr = handler;
    u->isr_arg = arg;
    pthread_mutex_unlock(&g_intr_m);
    *ret = &slots[port];
    return ESP_OK;
}

esp_err_t ll_intr_free(intr_handle_t handle)
{
    uart_dev_t *u = &g_uart[handle->source - 27];
    pthread_mutex_lock(&g_intr_m);
    u->isr = NULL;
    pthread_mutex_unlock(&g_intr_m);
    return ESP_OK;
}

static uint64_t mono_us(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000u + (uint64_t)ts.tv_nsec / 1000u;
}

static volatile uint64_t g_hw_gap_us;
static volatile unsigned g_hw_iters;

static void *hw_thread(void *arg)
{
    (void)arg;
    uint64_t last = mono_us();
    while (g_hw_run) {
        uint64_t t = mono_us();
        if (t - last > g_hw_gap_us)
            g_hw_gap_us = t - last;
        last = t;
        g_hw_iters++;
        for (int p = 0; p < 3; p++) {
            uart_dev_t *u = &g_uart[p];
            uart_model_wire_step(u, UART_LL_FIFO_DEF_LEN);
            pthread_mutex_lock(&g_intr_m);
            if (u->isr) {
                LK(u);
                model_update(u);
                bool pend = (u->raw & u->ena) != 0;
                UK(u);
                if (pend) {
                    u->isr_calls++;
                    u->isr(u->isr_arg);
                }
            }
            pthread_mutex_unlock(&g_intr_m);
        }
        usleep(200);
    }
    return NULL;
}

/* ---- helpers ---- */

static uint32_t now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint32_t)(ts.tv_sec * 1000u + ts.tv_nsec / 1000000u);
}

static void model_reset(int port)
{
    uart_dev_t *u = &g_uart[port];
    LK(u);
    memset(u, 0, offsetof(uart_dev_t, m));
    UK(u);
    g_periph_atomic = g_clk_enable = g_clk_disable = g_gpio_route_out = g_gpio_release = 0;
    g_iomux_out = g_iomux_in = g_matrix_in = g_reserve = g_const_one_connects = 0;
}

/* The rate the wire runs at, from the divider and the clock the block is really on. */
static bool near_baud(uint32_t got, uint32_t want)
{
    return got * 100 >= want * 99 && got * 100 <= want * 101;
}

static bool wire_idle(uart_dev_t *u, uint32_t ms)
{
    uint32_t t0 = now_ms();
    while (now_ms() - t0 < ms) {
        pthread_mutex_lock(&u->m);
        bool idle = !u->tx_n && !u->shifter;
        pthread_mutex_unlock(&u->m);
        if (idle)
            return true;
        usleep(500);
    }
    return false;
}

static duneos_hal_uart_t *open_port(int port, int tx, int rx, bool console)
{
    duneos_hal_uart_config_t cfg = { .port = port, .baud_rate = 460800, .tx_pin = tx, .rx_pin = rx,
                                     .rx_buf_size = 0, .use_as_console = console };
    return duneos_hal_uart_init(&cfg);
}

/* What the test waits for it waits for by its condition, not by a time: a loaded host runs the
 * interrupt thread late, never wrongly, and the budget only turns a hang into a failure. */
#define WAIT_BUDGET_MS 20000u
/* The contract is a read that ends within 100 ms; one that returns at once is well under it. */
#define READ_BOUND_MS 90u
#define CHECK_WAIT(cond) do {                                                    \
    uint32_t tw_ = now_ms();                                                     \
    while (!(cond) && now_ms() - tw_ < WAIT_BUDGET_MS)                           \
        usleep(200);                                                             \
    CHECK(cond);                                                                 \
} while (0)

static unsigned model_tx_n(uart_dev_t *u)
{
    pthread_mutex_lock(&u->m);
    unsigned n = u->tx_n;
    pthread_mutex_unlock(&u->m);
    return n;
}

static unsigned model_rx_n(uart_dev_t *u)
{
    pthread_mutex_lock(&u->m);
    unsigned n = u->rx_n;
    pthread_mutex_unlock(&u->m);
    return n;
}

/* A check that nothing happens (no interrupt storm) is made over a count of passes of the
 * interrupt thread, not over a time: a loaded host runs fewer of them, and then it would see less. */
static void hw_passes(unsigned n)
{
    unsigned t0 = g_hw_iters;
    CHECK_WAIT(g_hw_iters - t0 >= n);
}

/* The sender of a lossless test: it never puts a byte at the pin while the FIFO is full, so what
 * the receiver gets does not depend on how late the interrupt thread runs. The tests of a loss
 * feed with uart_model_rx_feed() and no wait, which overflows by construction. */
static void feed_flow(uart_dev_t *u, const uint8_t *b, unsigned n, unsigned chunk)
{
    for (unsigned i = 0; i < n; i += chunk) {
        unsigned c = n - i < chunk ? n - i : chunk;
        uint32_t t0 = now_ms();
        while (model_rx_n(u) + c > UART_LL_FIFO_DEF_LEN && now_ms() - t0 < WAIT_BUDGET_MS)
            usleep(100);
        uart_model_rx_feed(u, b + i, c);
    }
}

static unsigned drain_reads(duneos_hal_uart_t *h, uint8_t *out, unsigned cap)
{
    unsigned total = 0;
    for (;;) {
        int n = duneos_hal_uart_read(h, out + total, cap - total);
        if (n <= 0)
            break;
        total += (unsigned)n;
    }
    return total;
}

/* ---- the cases ---- */

static void test_console_takeover_keeps_the_line(void)
{
    uart_dev_t *u = &g_uart[0];
    model_reset(0);
    u->sclk = 2;
    uart_ll_set_baudrate(u, 115200, 40000000u);
    u->bus_clock = u->sclk_on = true;
    uint8_t queued[40];
    memset(queued, 'Q', sizeof queued);
    uart_ll_write_txfifo(u, queued, sizeof queued);
    uint8_t stale[5] = { 1, 2, 3, 4, 5 };
    uart_model_rx_feed(u, stale, sizeof stale);
    uart_model_raise(u, UART_INTR_FRAM_ERR);
    u->ena = UART_INTR_BRK_DET | UART_INTR_PARITY_ERR;

    duneos_hal_uart_t *h = open_port(0, 43, 44, true);
    CHECK(h != NULL);
    if (!h) return;

    CHECK_INT(u->resets, 0);
    CHECK(wire_idle(u, 200));
    CHECK(u->wire_n >= 40);
    unsigned old_rate = 0;
    for (unsigned i = 0; i < 40 && i < u->wire_n; i++)
        old_rate += (u->wire[i] == 'Q' && near_baud(u->wire_baud[i], 115200));
    CHECK_INT(old_rate, 40);
    CHECK(u->rxfifo_rsts >= 1);
    CHECK(near_baud(uart_model_baud(u), 460800));
    CHECK_INT(u->sclk, 1);
    CHECK_INT(u->bits, UART_DATA_8_BITS);
    CHECK_INT(u->parity, UART_PARITY_DISABLE);
    CHECK_INT(u->stop, UART_STOP_BITS_1);
    CHECK_INT(u->rx_full_thr, 64);
    CHECK_INT(u->rx_tout, 100);
    CHECK_INT(u->ena & ~UART_INTR_TXFIFO_EMPTY,
              UART_INTR_RXFIFO_FULL | UART_INTR_RXFIFO_TOUT | UART_INTR_RXFIFO_OVF);
    CHECK_INT(u->raw & UART_INTR_FRAM_ERR, 0);
    CHECK(u->bus_clock && u->sclk_on);
    CHECK_INT(g_iomux_out, 1);
    CHECK_INT(g_iomux_in, 1);
    CHECK_INT(g_gpio_route_out, 0);

    uint8_t buf[8];
    CHECK_INT(duneos_hal_uart_read(h, buf, sizeof buf), 0);

    unsigned before = u->wire_n;
    CHECK_INT(duneos_hal_uart_console_write("a\nb", 3), 3);
    CHECK(wire_idle(u, 200));
    CHECK_INT(u->wire_n - before, 4);
    CHECK(memcmp(u->wire + before, "a\r\nb", 4) == 0);
    CHECK(near_baud(u->wire_baud[before], 460800));

    duneos_hal_uart_deinit(h);
    CHECK(u->bus_clock && u->sclk_on);
    CHECK_INT(g_clk_disable, 0);
}

static void test_non_console_port_is_reset_and_released(void)
{
    uart_dev_t *u = &g_uart[1];
    model_reset(1);
    duneos_hal_uart_t *h = open_port(1, 17, 18, false);
    CHECK(h != NULL);
    if (!h) return;
    CHECK_INT(u->resets, 1);
    CHECK(u->bus_clock && u->sclk_on);
    CHECK_INT(g_clk_enable, 1);
    CHECK_INT(g_iomux_out + g_iomux_in, 2);
    CHECK(u->isr != NULL);
    uint8_t b = 'k';
    CHECK_INT(duneos_hal_uart_console_write(&b, 1), -1);
    CHECK_INT(errno, ENODEV);
    duneos_hal_uart_deinit(h);
    CHECK(u->isr == NULL);
    CHECK(!u->bus_clock && !u->sclk_on);
    CHECK_INT(g_clk_disable, g_clk_enable);
    CHECK_INT(g_gpio_release, 2);

    model_reset(1);
    h = open_port(1, 20, -1, false);
    CHECK(h != NULL);
    CHECK_INT(g_const_one_connects, 1);
    CHECK_INT(g_matrix_in, 0);
    CHECK_INT(g_gpio_route_out, 1);
    duneos_hal_uart_deinit(h);
}

static void test_console_sink_exists_only_while_open(void)
{
    uart_dev_t *u = &g_uart[0];
    model_reset(0);
    errno = 0;
    CHECK_INT(duneos_hal_uart_console_write("x", 1), -1);
    CHECK_INT(errno, ENODEV);

    duneos_hal_uart_t *h = open_port(0, 43, 44, false);
    CHECK(h != NULL);
    errno = 0;
    CHECK_INT(duneos_hal_uart_console_write("x", 1), -1);
    CHECK_INT(errno, ENODEV);
    duneos_hal_uart_deinit(h);

    h = open_port(0, 43, 44, true);
    CHECK(h != NULL);
    CHECK_INT(duneos_hal_uart_console_write("x", 1), 1);
    duneos_hal_uart_deinit(h);
    CHECK_INT(duneos_hal_uart_console_write("x", 1), -1);

    h = open_port(2, 20, 21, true);
    CHECK(h != NULL);
    errno = 0;
    CHECK_INT(duneos_hal_uart_console_write("x", 1), -1);
    duneos_hal_uart_deinit(h);
    (void)u;
}

static void test_write_all_bytes_in_order(void)
{
    uart_dev_t *u = &g_uart[1];
    model_reset(1);
    duneos_hal_uart_t *h = open_port(1, 17, 18, false);
    CHECK(h != NULL);
    if (!h) return;
    uint8_t msg[1000];
    for (unsigned i = 0; i < sizeof msg; i++) msg[i] = (uint8_t)(i * 7);
    CHECK_INT(duneos_hal_uart_write(h, msg, sizeof msg), 1000);
    CHECK_INT(duneos_hal_uart_write(h, msg, 0), 0);
    CHECK(u->tx_empty_enabled > 0);
    CHECK_INT(duneos_hal_uart_drain(h, 500), 0);
    CHECK_INT(u->wire_n, 1000);
    CHECK(memcmp(u->wire, msg, sizeof msg) == 0);
    CHECK_INT(u->tx_overruns, 0);
    unsigned calls = u->isr_calls;
    CHECK_WAIT(!(u->ena & UART_INTR_TXFIFO_EMPTY));
    CHECK(u->isr_calls - calls < 5);
    duneos_hal_uart_deinit(h);
}

static duneos_hal_uart_t *g_wh;
static const char A_LINE[] = "console line of the log, a whole one, 0123456789\n";
static const char A_WIRE[] = "console line of the log, a whole one, 0123456789\r\n";
static const char B_MSG[]  = "BBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBB";

static void *writer_a(void *arg)
{
    (void)arg;
    for (int i = 0; i < 150; i++)
        duneos_hal_uart_console_write(A_LINE, sizeof A_LINE - 1);
    return NULL;
}

static void *writer_b(void *arg)
{
    (void)arg;
    for (int i = 0; i < 150; i++)
        duneos_hal_uart_write(g_wh, B_MSG, sizeof B_MSG - 1);
    return NULL;
}

static void test_two_writers_never_interleave(void)
{
    uart_dev_t *u = &g_uart[0];
    model_reset(0);
    g_wh = open_port(0, 43, 44, true);
    CHECK(g_wh != NULL);
    if (!g_wh) return;
    pthread_t a, b;
    pthread_create(&a, NULL, writer_a, NULL);
    pthread_create(&b, NULL, writer_b, NULL);
    pthread_join(a, NULL);
    pthread_join(b, NULL);
    CHECK(wire_idle(u, 1000));

    unsigned la = sizeof A_WIRE - 1, lb = sizeof B_MSG - 1, na = 0, nb = 0, pos = 0, bad = 0;
    while (pos < u->wire_n) {
        if (pos + la <= u->wire_n && !memcmp(u->wire + pos, A_WIRE, la)) { pos += la; na++; }
        else if (pos + lb <= u->wire_n && !memcmp(u->wire + pos, B_MSG, lb)) { pos += lb; nb++; }
        else { bad++; break; }
    }
    CHECK_INT(bad, 0);
    CHECK_INT(na, 150);
    CHECK_INT(nb, 150);
    CHECK_INT(u->tx_overruns, 0);
    duneos_hal_uart_deinit(g_wh);
}

static void test_receive_paths(void)
{
    uart_dev_t *u = &g_uart[0];
    model_reset(0);
    duneos_hal_uart_t *h = open_port(0, 43, 44, true);
    CHECK(h != NULL);
    if (!h) return;
    uint8_t in[300], out[300];
    for (unsigned i = 0; i < sizeof in; i++) in[i] = (uint8_t)(i ^ 0x5a);

    uart_model_rx_feed(u, in, 100);
    CHECK_INT(duneos_hal_uart_read(h, out, 100), 100);
    CHECK(memcmp(in, out, 100) == 0);

    feed_flow(u, in, sizeof in, 50);
    CHECK_INT(u->rx_overflows, 0);
    unsigned got = drain_reads(h, out, sizeof out);
    CHECK_INT(got, 300);
    CHECK(memcmp(in, out, 300) == 0);
    duneos_hal_uart_deinit(h);
}

static void test_flood_without_reader_recovers(void)
{
    uart_dev_t *u = &g_uart[0];
    model_reset(0);
    duneos_hal_uart_t *h = open_port(0, 43, 44, true);
    CHECK(h != NULL);
    if (!h) return;
    uint8_t in[2000], out[2000];
    for (unsigned i = 0; i < sizeof in; i++) in[i] = (uint8_t)(i * 13 + 1);

    unsigned rsts = u->rxfifo_rsts;
    feed_flow(u, in, 256, 32);
    CHECK_WAIT(model_rx_n(u) == 0);
    uart_model_rx_feed(u, in + 256, sizeof in - 256);
    CHECK_WAIT(u->rxfifo_rsts > rsts);
    unsigned calls = u->isr_calls;
    hw_passes(100);
    CHECK(u->isr_calls - calls < 50);
    CHECK(u->rx_overflows > 0);

    unsigned got = drain_reads(h, out, sizeof out);
    CHECK(got >= 256);
    CHECK(got <= 384);
    CHECK(memcmp(in, out, 256) == 0);

    uint8_t fresh[10] = { 9, 8, 7, 6, 5, 4, 3, 2, 1, 0 };
    uart_model_rx_feed(u, fresh, sizeof fresh);
    CHECK_INT(duneos_hal_uart_read(h, out, sizeof fresh), 10);
    CHECK(memcmp(fresh, out, 10) == 0);
    duneos_hal_uart_deinit(h);
}

static void test_baud_change_and_back_loses_nothing(void)
{
    uart_dev_t *u = &g_uart[0];
    model_reset(0);
    duneos_hal_uart_t *h = open_port(0, 43, 44, true);
    CHECK(h != NULL);
    if (!h) return;
    unsigned rsts = u->rxfifo_rsts;
    uint8_t in[40], out[40];
    for (unsigned i = 0; i < sizeof in; i++) in[i] = (uint8_t)(100 + i);

    uart_model_rx_feed(u, in, 20);
    duneos_hal_uart_line_t slow = { 9600, 8, DUNEOS_HAL_UART_PARITY_EVEN, 2, false };
    CHECK_INT(duneos_hal_uart_configure(h, &slow), 0);
    CHECK(near_baud(uart_model_baud(u), 9600));
    CHECK_INT(u->parity, UART_PARITY_EVEN);
    CHECK_INT(u->stop, UART_STOP_BITS_2);
    uart_model_rx_feed(u, in + 20, 20);
    duneos_hal_uart_line_t fast = { 460800, 8, DUNEOS_HAL_UART_PARITY_NONE, 1, false };
    CHECK_INT(duneos_hal_uart_configure(h, &fast), 0);
    CHECK(near_baud(uart_model_baud(u), 460800));
    CHECK_INT(u->parity, UART_PARITY_DISABLE);
    CHECK_INT(u->resets, 0);
    CHECK_INT(u->rxfifo_rsts, rsts);
    CHECK_INT(duneos_hal_uart_read(h, out, sizeof out), 40);
    CHECK(memcmp(in, out, sizeof in) == 0);

    duneos_hal_uart_line_t bad = fast;
    bad.rts_cts = true;
    errno = 0;
    CHECK_INT(duneos_hal_uart_configure(h, &bad), -1);
    CHECK_INT(errno, EINVAL);
    bad = fast; bad.data_bits = 4;
    CHECK_INT(duneos_hal_uart_configure(h, &bad), -1);
    bad = fast; bad.stop_bits = 3;
    CHECK_INT(duneos_hal_uart_configure(h, &bad), -1);
    bad = fast; bad.baud_rate = 0;
    errno = 0;
    CHECK_INT(duneos_hal_uart_configure(h, &bad), -1);
    CHECK_INT(errno, EIO);
    CHECK(near_baud(uart_model_baud(u), 460800));

    for (int bits = 5; bits <= 8; bits++) {
        duneos_hal_uart_line_t l = { 115200, (uint8_t)bits, DUNEOS_HAL_UART_PARITY_ODD, 1, false };
        CHECK_INT(duneos_hal_uart_configure(h, &l), 0);
        CHECK_INT(u->bits, UART_DATA_5_BITS + bits - 5);
        CHECK_INT(u->parity, UART_PARITY_ODD);
    }
    duneos_hal_uart_deinit(h);
}

static void test_break_reads_a_zero_and_goes_on(void)
{
    uart_dev_t *u = &g_uart[0];
    model_reset(0);
    duneos_hal_uart_t *h = open_port(0, 43, 44, true);
    CHECK(h != NULL);
    if (!h) return;
    uint8_t z = 0, out[4];
    uart_model_rx_feed(u, &z, 1);
    uart_model_raise(u, UART_INTR_BRK_DET | UART_INTR_FRAM_ERR | UART_INTR_PARITY_ERR);
    CHECK_INT(duneos_hal_uart_read(h, out, sizeof out), 1);
    CHECK_INT(out[0], 0);
    hw_passes(100);
    CHECK(u->isr_calls < 50);
    CHECK_INT(u->ena & (UART_INTR_BRK_DET | UART_INTR_FRAM_ERR | UART_INTR_PARITY_ERR), 0);
    uint8_t after[3] = { 'o', 'k', '!' };
    uart_model_rx_feed(u, after, 3);
    CHECK_INT(duneos_hal_uart_read(h, out, 3), 3);
    CHECK(memcmp(out, after, 3) == 0);
    duneos_hal_uart_deinit(h);
}

static void test_read_bounds_in_time(void)
{
    uart_dev_t *u = &g_uart[0];
    model_reset(0);
    duneos_hal_uart_t *h = open_port(0, 43, 44, true);
    CHECK(h != NULL);
    if (!h) return;
    uint8_t out[10];

    uint32_t t0 = now_ms();
    CHECK_INT(duneos_hal_uart_read(h, out, sizeof out), 0);
    uint32_t idle = now_ms() - t0;
    CHECK(idle >= 90 && idle <= 250);

    t0 = now_ms();
    CHECK_INT(duneos_hal_uart_read(h, out, 0), 0);
    CHECK(now_ms() - t0 < READ_BOUND_MS);

    uint8_t three[3] = { 1, 2, 3 };
    uart_model_rx_feed(u, three, 3);
    t0 = now_ms();
    CHECK_INT(duneos_hal_uart_read(h, out, sizeof out), 3);
    uint32_t part = now_ms() - t0;
    CHECK(part >= 90 && part <= 250);
    duneos_hal_uart_deinit(h);
}

static duneos_hal_uart_t *g_rh;
static pthread_mutex_t g_cnt_m = PTHREAD_MUTEX_INITIALIZER;
static unsigned g_counts[256];
static volatile bool g_readers_stop;

static void *reader_thread(void *arg)
{
    unsigned step = (unsigned)(uintptr_t)arg;
    uint8_t buf[16];
    while (!g_readers_stop) {
        int n = duneos_hal_uart_read(g_rh, buf, step);
        if (n <= 0)
            continue;
        pthread_mutex_lock(&g_cnt_m);
        for (int i = 0; i < n; i++) g_counts[buf[i]]++;
        pthread_mutex_unlock(&g_cnt_m);
    }
    return NULL;
}

static void test_two_readers_share_without_loss_or_duplicate(void)
{
    uart_dev_t *u = &g_uart[0];
    model_reset(0);
    memset(g_counts, 0, sizeof g_counts);
    g_rh = open_port(0, 43, 44, true);
    CHECK(g_rh != NULL);
    if (!g_rh) return;
    pthread_t r1, r2;
    pthread_create(&r1, NULL, reader_thread, (void *)(uintptr_t)1);
    pthread_create(&r2, NULL, reader_thread, (void *)(uintptr_t)7);
    uint8_t in[2048];
    for (unsigned i = 0; i < sizeof in; i++) in[i] = (uint8_t)i;
    g_readers_stop = false;
    feed_flow(u, in, sizeof in, 16);
    unsigned bad = 0, total = 0;
    uint32_t t0 = now_ms();
    do {
        pthread_mutex_lock(&g_cnt_m);
        total = 0;
        for (int v = 0; v < 256; v++) total += g_counts[v];
        pthread_mutex_unlock(&g_cnt_m);
        if (total < sizeof in)
            usleep(200);
    } while (total < sizeof in && now_ms() - t0 < WAIT_BUDGET_MS);
    g_readers_stop = true;
    pthread_join(r1, NULL);
    pthread_join(r2, NULL);
    total = 0;
    for (int v = 0; v < 256; v++) { total += g_counts[v]; bad += g_counts[v] != 8; }
    CHECK_INT(u->rx_overflows, 0);
    CHECK_INT(total, 2048);
    CHECK_INT(bad, 0);
    duneos_hal_uart_deinit(g_rh);
}

static void test_drain_is_bounded(void)
{
    uart_dev_t *u = &g_uart[1];
    model_reset(1);
    duneos_hal_uart_t *h = open_port(1, 17, 18, false);
    CHECK(h != NULL);
    if (!h) return;
    CHECK_INT(duneos_hal_uart_drain(h, 50), 0);

    u->stuck_tx = true;
    CHECK_INT(duneos_hal_uart_write(h, "0123456789", 10), 10);
    uint32_t t0 = now_ms();
    errno = 0;
    CHECK_INT(duneos_hal_uart_drain(h, 50), -1);
    CHECK_INT(errno, ETIMEDOUT);
    uint32_t spent = now_ms() - t0;
    CHECK(spent >= 45 && spent <= 300);

    u->stuck_tx = false;
    CHECK_INT(duneos_hal_uart_drain(h, 200), 0);
    duneos_hal_uart_deinit(h);
}

static void *big_writer(void *arg)
{
    static uint8_t big[400];
    duneos_hal_uart_write((duneos_hal_uart_t *)arg, big, sizeof big);
    return NULL;
}

static void test_drain_gives_up_on_a_held_writer_lock(void)
{
    uart_dev_t *u = &g_uart[1];
    model_reset(1);
    duneos_hal_uart_t *h = open_port(1, 17, 18, false);
    CHECK(h != NULL);
    if (!h) return;
    u->stuck_tx = true;
    pthread_t w;
    pthread_create(&w, NULL, big_writer, h);
    CHECK_WAIT(model_tx_n(u) == UART_LL_FIFO_DEF_LEN);
    uint32_t t0 = now_ms();
    errno = 0;
    CHECK_INT(duneos_hal_uart_drain(h, 40), -1);
    CHECK_INT(errno, ETIMEDOUT);
    CHECK(now_ms() - t0 <= 300);
    u->stuck_tx = false;
    pthread_join(w, NULL);
    CHECK(wire_idle(u, 500));
    CHECK_INT(u->tx_overruns, 0);
    duneos_hal_uart_deinit(h);
}

static void test_flush_rx_empties_ring_and_fifo(void)
{
    uart_dev_t *u = &g_uart[0];
    model_reset(0);
    duneos_hal_uart_t *h = open_port(0, 43, 44, true);
    CHECK(h != NULL);
    if (!h) return;
    uint8_t in[330];
    memset(in, 0x33, sizeof in);
    feed_flow(u, in, 330, 32);
    CHECK_WAIT(model_rx_n(u) == 74);
    CHECK_INT(duneos_hal_uart_flush_rx(h), 0);
    uint8_t out[8];
    CHECK_INT(duneos_hal_uart_read(h, out, sizeof out), 0);
    uint8_t fresh[2] = { 7, 8 };
    uart_model_rx_feed(u, fresh, 2);
    CHECK_INT(duneos_hal_uart_read(h, out, 2), 2);
    CHECK_INT(out[0], 7);
    duneos_hal_uart_deinit(h);
}

/* A byte that comes in behind the emptying of the FIFO has its time-out raised once the line has
 * been idle: here already, before the handler gets to its clear (an interrupt of higher priority
 * held it for longer than the time-out). The event must not be lost with the status. */
static void byte_behind_the_emptying(void *arg)
{
    uart_dev_t *u = arg;
    uint8_t x = 'X';
    uart_model_rx_feed(u, &x, 1);
    pthread_mutex_lock(&u->m);
    model_update(u);
    pthread_mutex_unlock(&u->m);
}

static void test_a_byte_behind_the_emptying_keeps_its_timeout(void)
{
    uart_dev_t *u = &g_uart[0];
    model_reset(0);
    duneos_hal_uart_t *h = open_port(0, 43, 44, true);
    CHECK(h != NULL);
    if (!h) return;
    uint8_t in[5] = { 1, 2, 3, 4, 5 }, out[16];
    u->after_read = byte_behind_the_emptying;
    uart_model_rx_feed(u, in, sizeof in);
    CHECK_INT(duneos_hal_uart_read(h, out, 6), 6);
    CHECK_INT(out[5], 'X');

    /* the same with the receive interrupts held off by a full ring and brought back by a read */
    uint8_t flood[266];
    for (unsigned i = 0; i < sizeof flood; i++) flood[i] = (uint8_t)i;
    feed_flow(u, flood, sizeof flood, 32);
    CHECK_WAIT(model_rx_n(u) == 10 && h->rx_stalled);
    u->after_read = byte_behind_the_emptying;
    uint8_t big[256];
    CHECK_INT(duneos_hal_uart_read(h, big, sizeof big), 256);
    CHECK_INT(duneos_hal_uart_read(h, out, 11), 11);
    CHECK_INT(out[10], 'X');
    duneos_hal_uart_deinit(h);
}

/* The same for a threshold crossed behind the emptying, on a block whose FULL bit is raised by the
 * crossing and does not stay up while the FIFO holds more than the threshold: with no time-out to
 * come (the bytes are not idle yet) the handler's own look at the FIFO is the only thing left. */
static void crossing_behind_the_emptying(void *arg)
{
    uart_dev_t *u = arg;
    uint8_t y[70];
    memset(y, 'Y', sizeof y);
    uart_model_rx_feed(u, y, sizeof y);
    pthread_mutex_lock(&u->m);
    u->tout_pending = false;
    pthread_mutex_unlock(&u->m);
}

static void test_a_threshold_crossed_behind_the_emptying_is_seen(void)
{
    uart_dev_t *u = &g_uart[0];
    model_reset(0);
    u->full_edge = true;
    duneos_hal_uart_t *h = open_port(0, 43, 44, true);
    CHECK(h != NULL);
    if (!h) return;
    uint8_t in[64], out[140];
    memset(in, 'a', sizeof in);
    u->after_read = crossing_behind_the_emptying;
    uart_model_rx_feed(u, in, sizeof in);
    CHECK_INT(duneos_hal_uart_read(h, out, 134), 134);
    CHECK_INT(out[133], 'Y');
    duneos_hal_uart_deinit(h);
}

/* A block whose FULL bit stays up while the FIFO holds the threshold: the handler clears it after
 * the emptying, so it is found raised once for one crossing and not a second time. */
static void test_full_is_found_once_per_crossing(void)
{
    uart_dev_t *u = &g_uart[0];
    model_reset(0);
    u->full_sticky = true;
    duneos_hal_uart_t *h = open_port(0, 43, 44, true);
    CHECK(h != NULL);
    if (!h) return;
    uint8_t in[64], out[64];
    memset(in, 'b', sizeof in);
    uart_model_rx_feed(u, in, sizeof in);
    CHECK_INT(duneos_hal_uart_read(h, out, sizeof out), 64);
    hw_passes(100);
    CHECK_INT(u->full_passes, 1);
    duneos_hal_uart_deinit(h);
}

static void test_console_lines_of_every_length(void)
{
    uart_dev_t *u = &g_uart[0];
    model_reset(0);
    duneos_hal_uart_t *h = open_port(0, 43, 44, true);
    CHECK(h != NULL);
    if (!h) return;
    char line[200], want[400];
    unsigned bad = 0, off = u->wire_n;
    for (unsigned len = 1; len <= 150; len++) {
        unsigned w = 0;
        for (unsigned i = 0; i < len; i++) {
            char c = (i % 7 == 6 || i == len - 1) ? '\n' : (char)('a' + (i + len) % 26);
            line[i] = c;
            if (c == '\n') { want[w++] = '\r'; want[w++] = '\n'; }
            else want[w++] = c;
        }
        CHECK_INT(duneos_hal_uart_console_write(line, len), (int)len);
        CHECK(wire_idle(u, 500));
        bad += u->wire_n - off != w || memcmp(u->wire + off, want, w) != 0;
        off = u->wire_n;
    }
    CHECK_INT(bad, 0);
    duneos_hal_uart_deinit(h);
}

static void test_a_refused_interrupt_leaves_the_pads_and_the_clock(void)
{
    uart_dev_t *u = &g_uart[1];
    model_reset(1);
    g_intr_fail = true;
    errno = 0;
    CHECK(open_port(1, 17, 18, false) == NULL);
    CHECK_INT(errno, EIO);
    CHECK_INT(g_iomux_out + g_iomux_in + g_matrix_in + g_gpio_route_out, 0);
    CHECK_INT(g_clk_disable, g_clk_enable);
    CHECK(!u->bus_clock && !u->sclk_on);

    uart_dev_t *c = &g_uart[0];
    model_reset(0);
    c->sclk = 2;
    uart_ll_set_baudrate(c, 115200, 40000000u);
    CHECK(open_port(0, 43, 44, true) == NULL);
    CHECK_INT(c->sclk, 2);
    CHECK(near_baud(uart_model_baud(c), 115200));
    CHECK_INT(g_iomux_out + g_iomux_in + g_gpio_route_out, 0);
    CHECK_INT(g_gpio_release, 0);
    g_intr_fail = false;
    CHECK_INT(duneos_hal_uart_console_write("x", 1), -1);
}

/* How long a sleeping reader takes to see a byte is measured from the moment the byte is put at
 * the pin, never from the start of the test: how late the feeder itself ran is the host's. */
#define WAKE_LATENCY_MS 50u
static volatile uint32_t g_fed_at;

static void *late_feeder_slow(void *arg)
{
    usleep(250000);
    uint8_t b = 0x43;
    uart_model_rx_feed((uart_dev_t *)arg, &b, 1);
    return NULL;
}

static void *late_feeder(void *arg)
{
    uint32_t t0 = now_ms();
    while (__atomic_load_n(&g_sleepers, __ATOMIC_ACQUIRE) < 1 && now_ms() - t0 < WAIT_BUDGET_MS)
        usleep(100);
    uint8_t b = 0x42;
    g_fed_at = now_ms();
    uart_model_rx_feed((uart_dev_t *)arg, &b, 1);
    return NULL;
}

static void test_a_byte_wakes_a_sleeping_reader_at_once(void)
{
    uart_dev_t *u = &g_uart[0];
    model_reset(0);
    duneos_hal_uart_t *h = open_port(0, 43, 44, true);
    CHECK(h != NULL);
    if (!h) return;
    pthread_t f;
    pthread_create(&f, NULL, late_feeder, u);
    uint8_t out[4];
    CHECK_INT(duneos_hal_uart_read(h, out, 1), 1);
    uint32_t back = now_ms();
    pthread_join(f, NULL);
    CHECK(back - g_fed_at < WAKE_LATENCY_MS);
    duneos_hal_uart_deinit(h);
}

static void test_the_console_file_reads_the_ring(void)
{
    uart_dev_t *u = &g_uart[0];
    model_reset(0);
    uint8_t out[16];
    errno = 0;
    CHECK_INT(duneos_hal_uart_console_read(out, sizeof out, true), -1);
    CHECK_INT(errno, ENODEV);
    CHECK_INT(duneos_hal_uart_console_wait(5), -1);

    duneos_hal_uart_t *h = open_port(0, 43, 44, true);
    CHECK(h != NULL);
    if (!h) return;
    errno = 0;
    CHECK_INT(duneos_hal_uart_console_read(out, sizeof out, true), -1);
    CHECK_INT(errno, EWOULDBLOCK);
    uint32_t t0 = now_ms();
    CHECK_INT(duneos_hal_uart_console_wait(40), 0);
    CHECK(now_ms() - t0 >= 35);

    uint8_t in[6] = { 'a', '\r', 'b', '\r', '\n', 'c' };
    uart_model_rx_feed(u, in, sizeof in);
    CHECK_INT(duneos_hal_uart_console_wait(500), 1);
    int n = duneos_hal_uart_console_read(out, sizeof out, false);
    CHECK_INT(n, 6);
    CHECK_INT(out[1], '\n');
    CHECK_INT(out[3], '\n');
    pthread_t f;
    pthread_create(&f, NULL, late_feeder, u);
    t0 = now_ms();
    CHECK_INT(duneos_hal_uart_console_read(out, 1, false), 1);
    uint32_t back = now_ms();
    pthread_join(f, NULL);
    CHECK(back - g_fed_at < WAKE_LATENCY_MS);
    CHECK_INT(out[0], 0x42);
    duneos_hal_uart_deinit(h);
}

static void *held_writer(void *arg)
{
    static uint8_t big[200];
    duneos_hal_uart_write((duneos_hal_uart_t *)arg, big, sizeof big);
    return NULL;
}

/* The writer holds the lock for the first of these, and drain is given the second: a drain that
 * does not count its wait for the lock would end at their sum. The gap between the two outcomes is
 * the room a loaded host has before it is mistaken for the fault. */
#define DRAIN_LOCK_HELD_MS 120u
#define DRAIN_BUDGET_MS 200u

static void *unsticker(void *arg)
{
    usleep(DRAIN_LOCK_HELD_MS * 1000);
    ((uart_dev_t *)arg)->stuck_tx = false;
    return NULL;
}

static void test_drain_counts_the_wait_for_the_lock_in_its_time(void)
{
    uart_dev_t *u = &g_uart[1];
    model_reset(1);
    duneos_hal_uart_t *h = open_port(1, 17, 18, false);
    CHECK(h != NULL);
    if (!h) return;
    u->stuck_tx = true;
    u->wire_cap = 100;
    pthread_t w, k;
    pthread_create(&w, NULL, held_writer, h);
    CHECK_WAIT(model_tx_n(u) == UART_LL_FIFO_DEF_LEN);
    pthread_create(&k, NULL, unsticker, u);
    uint32_t t0 = now_ms();
    CHECK_INT(duneos_hal_uart_drain(h, DRAIN_BUDGET_MS), -1);
    uint32_t spent = now_ms() - t0;
    CHECK(spent >= DRAIN_BUDGET_MS - 10 && spent <= DRAIN_BUDGET_MS + 60);
    pthread_join(k, NULL);
    pthread_join(w, NULL);
    u->wire_cap = 0;
    CHECK(wire_idle(u, 500));
    duneos_hal_uart_deinit(h);
}

static duneos_hal_uart_t *g_lh;
static uint32_t g_lat[2];

static void *one_byte_reader(void *arg)
{
    unsigned i = (unsigned)(uintptr_t)arg;
    uint8_t b;
    int n = duneos_hal_uart_read(g_lh, &b, 1);
    g_lat[i] = n == 1 ? now_ms() : 0;
    return NULL;
}

static void test_two_sleeping_readers_both_wake_on_two_bytes(void)
{
    uart_dev_t *u = &g_uart[0];
    model_reset(0);
    g_lh = open_port(0, 43, 44, true);
    CHECK(g_lh != NULL);
    if (!g_lh) return;
    pthread_t r[2];
    pthread_create(&r[0], NULL, one_byte_reader, (void *)(uintptr_t)0);
    pthread_create(&r[1], NULL, one_byte_reader, (void *)(uintptr_t)1);
    CHECK_WAIT(__atomic_load_n(&g_sleepers, __ATOMIC_ACQUIRE) == 2);
    uint8_t two[2] = { 1, 2 };
    g_fed_at = now_ms();
    uart_model_rx_feed(u, two, 2);
    pthread_join(r[0], NULL);
    pthread_join(r[1], NULL);
    CHECK(g_lat[0] != 0 && g_lat[1] != 0);
    CHECK(g_lat[0] - g_fed_at < WAKE_LATENCY_MS && g_lat[1] - g_fed_at < WAKE_LATENCY_MS);
    duneos_hal_uart_deinit(g_lh);
}

static void test_a_stale_wake_does_not_end_a_read_early(void)
{
    uart_dev_t *u = &g_uart[0];
    model_reset(0);
    duneos_hal_uart_t *h = open_port(0, 43, 44, true);
    CHECK(h != NULL);
    if (!h) return;
    uint8_t b = 7, out[2];
    uart_model_rx_feed(u, &b, 1);
    CHECK_WAIT(model_rx_n(u) == 0);
    CHECK_INT(duneos_hal_uart_read(h, out, 1), 1);
    uint32_t t0 = now_ms();
    CHECK_INT(duneos_hal_uart_read(h, out, 1), 0);
    CHECK(now_ms() - t0 >= 90);
    duneos_hal_uart_deinit(h);
}

static void *console_waiter(void *arg)
{
    (void)arg;
    duneos_hal_uart_console_wait(300);
    return NULL;
}

static uint32_t g_reader_ms;

static void *console_reader(void *arg)
{
    (void)arg;
    uint8_t b;
    g_reader_ms = duneos_hal_uart_read(g_lh, &b, 1) == 1 ? now_ms() : 0;
    return NULL;
}

static void *blocked_console_reader(void *arg)
{
    uint8_t b;
    errno = 0;
    *(int *)arg = duneos_hal_uart_console_read(&b, 1, false);
    *((int *)arg + 1) = errno;
    return NULL;
}

static void test_console_read_edges(void)
{
    uart_dev_t *u = &g_uart[0];
    model_reset(0);
    duneos_hal_uart_t *h = open_port(0, 43, 44, true);
    CHECK(h != NULL);
    if (!h) return;
    uint8_t out[4];

    uint32_t t0 = now_ms();
    CHECK_INT(duneos_hal_uart_console_read(out, 0, false), 0);
    CHECK(now_ms() - t0 < READ_BOUND_MS);

    pthread_t f;
    pthread_create(&f, NULL, late_feeder_slow, u);
    t0 = now_ms();
    CHECK_INT(duneos_hal_uart_console_read(out, 1, false), 1);
    CHECK(now_ms() - t0 >= 240);
    pthread_join(f, NULL);

    int res[2] = { 777, 0 };
    pthread_t r;
    pthread_create(&r, NULL, blocked_console_reader, res);
    CHECK_WAIT(__atomic_load_n(&g_sleepers, __ATOMIC_ACQUIRE) == 1);
    duneos_hal_uart_deinit(h);
    t0 = now_ms();
    pthread_join(r, NULL);
    CHECK(now_ms() - t0 < 300);
    CHECK_INT(res[0], -1);
    CHECK_INT(res[1], ENODEV);
}

static void test_a_wait_leaves_the_wake_to_a_sleeping_reader(void)
{
    uart_dev_t *u = &g_uart[0];
    unsigned slow = 0;
    for (int trial = 0; trial < 8; trial++) {
        model_reset(0);
        g_lh = open_port(0, 43, 44, true);
        CHECK(g_lh != NULL);
        if (!g_lh) return;
        pthread_t w, r;
        g_reader_ms = 0;
        pthread_create(&w, NULL, console_waiter, NULL);
        CHECK_WAIT(__atomic_load_n(&g_sleepers, __ATOMIC_ACQUIRE) == 1);
        pthread_create(&r, NULL, console_reader, NULL);
        CHECK_WAIT(__atomic_load_n(&g_sleepers, __ATOMIC_ACQUIRE) == 2);
        uint8_t b = 5;
        g_fed_at = now_ms();
        uart_model_rx_feed(u, &b, 1);
        pthread_join(r, NULL);
        pthread_join(w, NULL);
        slow += g_reader_ms == 0 || g_reader_ms - g_fed_at >= WAKE_LATENCY_MS;
        duneos_hal_uart_deinit(g_lh);
    }
    CHECK_INT(slow, 0);
}

static void test_a_console_deinit_after_a_good_run_keeps_the_line_and_the_pads(void)
{
    uart_dev_t *u = &g_uart[0];
    model_reset(0);
    u->sclk = 2;
    uart_ll_set_baudrate(u, 115200, 40000000u);
    duneos_hal_uart_t *h = open_port(0, 43, 44, true);
    CHECK(h != NULL);
    if (!h) return;
    unsigned rel = g_gpio_release, io = g_iomux_out + g_iomux_in + g_gpio_route_out;
    duneos_hal_uart_deinit(h);
    CHECK_INT(g_gpio_release, rel);
    CHECK_INT(g_iomux_out + g_iomux_in + g_gpio_route_out, io);
    CHECK(near_baud(uart_model_baud(u), 460800));
    CHECK_INT(u->sclk, 1);
}

/* The Guition's connector pads are UART1's: on the default wiring ESP-IDF's pad calls would write
 * the OTG controller's pad-enable bit, a bus reset. Over the IO MUX path (the chip's own pads) and
 * the matrix path alike, init and deinit write none of it while the PHYs are swapped, and still
 * do on the default wiring (so the counter is not dead). */
static void test_the_connector_pads_write_no_usb_bit_while_the_phys_are_swapped(void)
{
    static const int pairs[][3] = { { 2, 26, 27 }, { 1, 26, 27 }, { 1, 24, 25 } };
    for (int swapped = 0; swapped <= 1; swapped++) {
        for (unsigned i = 0; i < sizeof pairs / sizeof pairs[0]; i++) {
            model_reset(pairs[i][0]);
            g_usb_bit_writes = 0;
            g_phys_swapped = swapped;
            memset(&g_io_mux, 0, sizeof g_io_mux);
            duneos_hal_uart_t *h = open_port(pairs[i][0], pairs[i][1], pairs[i][2], false);
            CHECK(h != NULL);
            if (!h) continue;
            duneos_hal_uart_deinit(h);
            if (swapped) {
                CHECK_INT((int)g_usb_bit_writes, 0);
            } else {
                CHECK(g_usb_bit_writes > 0);
            }
        }
    }
    g_phys_swapped = 0;

    model_reset(2);
    g_phys_swapped = 1;
    memset(&g_io_mux, 0, sizeof g_io_mux);
    duneos_hal_uart_t *h = open_port(2, 26, 27, false);
    CHECK(h != NULL);
    CHECK_INT((int)g_iomux_out, 0);
    CHECK_INT((int)g_iomux_in, 0);
    CHECK_INT((int)g_io_mux.gpio[26].mcu_sel, 1);
    CHECK_INT((int)g_io_mux.gpio[27].mcu_sel, 1);
    if (h) duneos_hal_uart_deinit(h);
    CHECK_INT((int)g_io_mux.gpio[26].mcu_sel, 1);
    g_phys_swapped = 0;
}

static void *deinit_reader(void *arg)
{
    uint8_t b;
    *(int *)arg = duneos_hal_uart_console_read(&b, 1, false);
    return NULL;
}

static void *deinit_waiter(void *arg)
{
    *(int *)arg = duneos_hal_uart_console_wait(30000);
    return NULL;
}

static void test_deinit_waits_for_the_tasks_inside_a_console_call(void)
{
    model_reset(0);
    duneos_hal_uart_t *h = open_port(0, 43, 44, true);
    CHECK(h != NULL);
    if (!h) return;
    int res[3] = { 99, 99, 99 };
    pthread_t t[3];
    g_destroy_with_callers = 0;
    pthread_create(&t[0], NULL, deinit_reader, &res[0]);
    pthread_create(&t[1], NULL, deinit_reader, &res[1]);
    pthread_create(&t[2], NULL, deinit_waiter, &res[2]);
    CHECK_WAIT(__atomic_load_n(&s_console_users, __ATOMIC_ACQUIRE) == 3);
    duneos_hal_uart_deinit(h);
    CHECK_INT(g_destroy_with_callers, 0);
    for (int i = 0; i < 3; i++)
        pthread_join(t[i], NULL);
    CHECK_INT(res[0], -1);
    CHECK_INT(res[1], -1);
    CHECK_INT(res[2], -1);
}

static void test_wait_and_take_serve_a_port_that_is_not_the_esp_console(void)
{
    uart_dev_t *u = &g_uart[1];
    uint8_t out[8];
    model_reset(1);
    duneos_hal_uart_t *h = open_port(1, 17, 18, true);       /* a shell console, but not ESP-IDF's */
    CHECK(h != NULL);
    if (!h) return;
    CHECK_INT(duneos_hal_uart_wait(h, 20), 0);
    uint8_t in[3] = { 'a', 'b', 'c' };
    uart_model_rx_feed(u, in, sizeof in);
    CHECK_INT(duneos_hal_uart_wait(h, 500), 1);
    CHECK_INT(duneos_hal_uart_take(h, out, sizeof out), 3);
    CHECK(memcmp(out, in, 3) == 0);
    CHECK_INT(duneos_hal_uart_take(h, out, sizeof out), 0);
    duneos_hal_uart_deinit(h);
}

static void test_wait_and_take_answer_for_their_own_handle_beside_a_console(void)
{
    uart_dev_t *c = &g_uart[0], *o = &g_uart[1];
    uint8_t out[8];
    model_reset(0);
    model_reset(1);
    duneos_hal_uart_t *hc = open_port(0, 43, 44, true);
    duneos_hal_uart_t *ho = open_port(1, 17, 18, false);
    CHECK(hc != NULL && ho != NULL);
    if (!hc || !ho) return;

    uint8_t one = 'x', two[2] = { 'y', 'z' };
    uart_model_rx_feed(o, &one, 1);
    CHECK_INT(duneos_hal_uart_wait(hc, 10), 0);              /* the console's ring is empty */
    CHECK_INT(duneos_hal_uart_wait(ho, 200), 1);
    CHECK_INT(duneos_hal_uart_take(hc, out, sizeof out), 0);
    CHECK_INT(duneos_hal_uart_take(ho, out, sizeof out), 1);
    CHECK_INT(out[0], 'x');

    uart_model_rx_feed(c, two, 2);
    CHECK_INT(duneos_hal_uart_wait(ho, 10), 0);
    CHECK_INT(duneos_hal_uart_take(ho, out, sizeof out), 0);
    CHECK_INT(duneos_hal_uart_wait(hc, 200), 1);
    CHECK_INT(duneos_hal_uart_take(hc, out, sizeof out), 2);
    CHECK_INT(out[1], 'z');
    duneos_hal_uart_deinit(ho);
    duneos_hal_uart_deinit(hc);                               /* hangs if a take or wait left itself counted */
}

static void test_init_refusals(void)
{
    model_reset(0);
    duneos_hal_uart_config_t cfg = { .port = 0, .baud_rate = 115200, .tx_pin = 43, .rx_pin = 44,
                                     .rx_buf_size = 100 };
    errno = 0;
    CHECK(duneos_hal_uart_init(&cfg) == NULL);
    CHECK_INT(errno, EINVAL);
    cfg.rx_buf_size = 256;
    cfg.port = 7;
    errno = 0;
    CHECK(duneos_hal_uart_init(&cfg) == NULL);
    CHECK_INT(errno, EINVAL);
    cfg.port = 0;
    cfg.tx_pin = 200;
    errno = 0;
    CHECK(duneos_hal_uart_init(&cfg) == NULL);
    CHECK_INT(errno, EINVAL);
    cfg.tx_pin = 43;
    cfg.baud_rate = 0;
    errno = 0;
    CHECK(duneos_hal_uart_init(&cfg) == NULL);
    CHECK_INT(errno, EIO);
    CHECK(g_uart[0].isr == NULL);
}

/* A hang is a failure that says so: the suite is a few seconds of work, and a build slot must
 * never wait on it for ever. */
static void on_watchdog(int sig)
{
    static const char msg[] = "test_hal_ll_uart: HUNG, no result in 120 s (watchdog)\n";
    (void)sig;
    if (write(2, msg, sizeof msg - 1) < 0) {}
    _exit(124);
}

static void diag(const char *name, int fails)
{
    if (!fails)
        return;
    fprintf(stderr, "  DIAG %s: hw thread longest gap %llu us;", name, (unsigned long long)g_hw_gap_us);
    for (int p = 0; p < 3; p++) {
        uart_dev_t *u = &g_uart[p];
        fprintf(stderr, " [port %d: rx_overflows %u tx_overruns %u]",
                p, u->rx_overflows, u->tx_overruns);
    }
    fprintf(stderr, "\n");
}

#define RUN(t) do { int f0 = t_fail; g_hw_gap_us = 0; t(); diag(#t, t_fail - f0); } while (0)

int main(void)
{
    signal(SIGALRM, on_watchdog);
    alarm(120);
    pthread_t hw;
    pthread_create(&hw, NULL, hw_thread, NULL);

    RUN(test_console_takeover_keeps_the_line);
    RUN(test_non_console_port_is_reset_and_released);
    RUN(test_console_sink_exists_only_while_open);
    RUN(test_write_all_bytes_in_order);
    RUN(test_two_writers_never_interleave);
    RUN(test_receive_paths);
    RUN(test_flood_without_reader_recovers);
    RUN(test_baud_change_and_back_loses_nothing);
    RUN(test_break_reads_a_zero_and_goes_on);
    RUN(test_read_bounds_in_time);
    RUN(test_two_readers_share_without_loss_or_duplicate);
    RUN(test_drain_is_bounded);
    RUN(test_drain_gives_up_on_a_held_writer_lock);
    RUN(test_flush_rx_empties_ring_and_fifo);
    RUN(test_a_byte_behind_the_emptying_keeps_its_timeout);
    RUN(test_a_threshold_crossed_behind_the_emptying_is_seen);
    RUN(test_full_is_found_once_per_crossing);
    RUN(test_console_lines_of_every_length);
    RUN(test_a_refused_interrupt_leaves_the_pads_and_the_clock);
    RUN(test_a_byte_wakes_a_sleeping_reader_at_once);
    RUN(test_the_console_file_reads_the_ring);
    RUN(test_drain_counts_the_wait_for_the_lock_in_its_time);
    RUN(test_two_sleeping_readers_both_wake_on_two_bytes);
    RUN(test_a_stale_wake_does_not_end_a_read_early);
    RUN(test_console_read_edges);
    RUN(test_a_wait_leaves_the_wake_to_a_sleeping_reader);
    RUN(test_a_console_deinit_after_a_good_run_keeps_the_line_and_the_pads);
    RUN(test_deinit_waits_for_the_tasks_inside_a_console_call);
    RUN(test_wait_and_take_serve_a_port_that_is_not_the_esp_console);
    RUN(test_wait_and_take_answer_for_their_own_handle_beside_a_console);
    RUN(test_init_refusals);
    RUN(test_the_connector_pads_write_no_usb_bit_while_the_phys_are_swapped);

    g_hw_run = false;
    pthread_join(hw, NULL);
    return t_report("test_hal_ll_uart");
}
