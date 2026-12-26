/*
 * UART HAL backend on the UART low-level layer (hal/uart_ll.h), not on ESP-IDF's esp_driver_uart
 * (ADR 085). The previous backend, kept only for comparison, is hal_uart_idf.c.
 *
 * One receive ring, filled by the interrupt straight from the FIFO; one mutex for the writers;
 * two binary semaphores (data received, the transmit FIFO has room). The clock and reset gates
 * and the interrupt line go through ll_idf.h.
 *
 * What the interrupt and the tasks share (the ring, the interrupt-enable register, the FIFO
 * reads) is guarded by one spinlock: the registers are read-modify-write words.
 */
#include "sdkconfig.h"

#include "duneos/hal_uart.h"
#include "duneos/klog.h"
#include "duneos/osal.h"

#include "ll_idf.h"

#include "esp_rom_gpio.h"
#include "esp_rom_sys.h"
#include "hal/gpio_ll.h"
#include "hal/gpio_types.h"
#include "hal/uart_ll.h"
#include "hal/uart_periph.h"
#include "soc/gpio_pins.h"
#include "soc/io_mux_reg.h"

#include <errno.h>
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>

static const char *TAG = "duneos/hal_uart";

#define DEFAULT_RX_BUF_SIZE 256u

/* A read waits this long for a first byte and again for each further one (ESP-IDF's
 * uart_read_bytes did the same with its tick count): an idle line returns 0 bytes, never -1, so
 * read_line's idle-reprint timer and SHELL_FLUSH_ON_START work, and a floating RX pin cannot
 * block a caller for ever. */
#define RX_WAIT_MS          100u
/* The writer wakes at this period even when no interrupt came, so a missed wake costs a
 * re-check, not a hang. */
#define TX_ROOM_POLL_MS     20u
/* ESP-IDF's default is 120 of 128: 8 bytes, 174 us at 460800 baud, to reach the interrupt
 * handler. Half the FIFO leaves 1.4 ms. */
#define RX_FULL_THRESH      64u
#define TX_EMPTY_THRESH     64u
/* The receive time-out: ESP-IDF's UART_TOUT_THRESH_DEFAULT of 10 characters of 10 bits. */
#define RX_TOUT_BITS        100u
#define ISR_PASSES_MAX      8u
#define TAKEOVER_DRAIN_MS   50u

#define RX_EVENTS    (UART_INTR_RXFIFO_FULL | UART_INTR_RXFIFO_TOUT)
#define INTR_ENABLED (RX_EVENTS | UART_INTR_RXFIFO_OVF)

struct duneos_hal_uart {
    uart_dev_t     *hw;
    intr_handle_t   intr;
    osal_mutex_t    tx_lock;
    osal_sem_t      tx_room;
    osal_sem_t      rx_data;
    osal_spinlock_t lock;
    uint16_t        rx_cap;
    uint16_t        rx_head;
    uint16_t        rx_cnt;
    uint8_t         port;
    bool            console;
    bool            rx_stalled;
    bool            skip_lf;
    bool            intr_up_ok;
    int             old_src;
    uint32_t        old_baud;
    int8_t          tx_pin;
    int8_t          rx_pin;
    int             clk_src;
    uint8_t         ring[];
};

/* The port ESP-IDF's console writes to, once its handle is open and use_as_console was asked. */
static duneos_hal_uart_t *s_console;
/* Tasks inside a console call. It lives outside the handle: a task that loaded s_console just
 * before deinit nulled it must be able to announce itself without touching memory deinit frees. */
static int s_console_users;

static duneos_hal_uart_t *console_enter(void)
{
    __atomic_add_fetch(&s_console_users, 1, __ATOMIC_ACQ_REL);
    duneos_hal_uart_t *h = __atomic_load_n(&s_console, __ATOMIC_ACQUIRE);
    if (!h || osal_in_isr()) {
        __atomic_sub_fetch(&s_console_users, 1, __ATOMIC_ACQ_REL);
        errno = ENODEV;
        return NULL;
    }
    return h;
}

static void console_leave(void)
{
    __atomic_sub_fetch(&s_console_users, 1, __ATOMIC_ACQ_REL);
}

/* ESP-IDF's console file ends a line the way CONFIG_LIBC_STDOUT_LINE_ENDING says. */
#if defined(CONFIG_LIBC_STDOUT_LINE_ENDING_LF)
#define CONSOLE_NL "\n"
#elif defined(CONFIG_LIBC_STDOUT_LINE_ENDING_CR)
#define CONSOLE_NL "\r"
#else
#define CONSOLE_NL "\r\n"
#endif

/* ------------------------------------------------------------------ receive */

static void ring_put(duneos_hal_uart_t *h, const uint8_t *src, uint32_t n)
{
    uint32_t head = h->rx_head;
    uint32_t first = h->rx_cap - head;
    if (first > n)
        first = n;
    memcpy(h->ring + head, src, first);
    memcpy(h->ring, src + first, n - first);
    h->rx_head = (uint16_t)((head + n) % h->rx_cap);
    h->rx_cnt = (uint16_t)(h->rx_cnt + n);
}

/* Move what the FIFO holds into the ring, as much as fits. What does not fit stays in the FIFO
 * (it has room for 128 more bytes before it overflows) and the receive interrupts stay off until
 * a reader makes room; they come back without a clear of the raw status, which would run after
 * the emptying (see uart_isr) and could wipe the time-out of a byte that came behind it. A stale
 * raw bit costs one interrupt that finds the FIFO empty. The caller holds h->lock. */
static void rx_fill(duneos_hal_uart_t *h)
{
    uint8_t chunk[16];
    uint32_t avail = uart_ll_get_rxfifo_len(h->hw);
    uint32_t room = (uint32_t)h->rx_cap - h->rx_cnt;
    uint32_t take = avail < room ? avail : room;
    uint32_t left = avail - take;

    while (take) {
        uint32_t n = take < sizeof chunk ? take : (uint32_t)sizeof chunk;
        uart_ll_read_rxfifo(h->hw, chunk, n);
        ring_put(h, chunk, n);
        take -= n;
    }

    if (left) {
        uart_ll_disable_intr_mask(h->hw, RX_EVENTS);
        h->rx_stalled = true;
    } else if (h->rx_stalled) {
        h->rx_stalled = false;
        uart_ll_ena_intr_mask(h->hw, RX_EVENTS);
    }
}

static size_t ring_pop(duneos_hal_uart_t *h, uint8_t *dst, size_t len)
{
    osal_critical_enter(&h->lock);
    size_t n = h->rx_cnt < len ? h->rx_cnt : len;
    if (n) {
        uint32_t tail = ((uint32_t)h->rx_head + h->rx_cap - h->rx_cnt) % h->rx_cap;
        uint32_t first = h->rx_cap - tail;
        if (first > n)
            first = (uint32_t)n;
        memcpy(dst, h->ring + tail, first);
        memcpy(dst + first, h->ring, n - first);
        h->rx_cnt = (uint16_t)(h->rx_cnt - n);
        if (h->rx_stalled)
            rx_fill(h);
    }
    bool more = h->rx_cnt != 0;
    osal_critical_exit(&h->lock);
    if (more)
        (void)osal_sem_give(h->rx_data);
    return n;
}

static void uart_isr(void *arg)
{
    duneos_hal_uart_t *h = arg;
    bool woken = false;

    for (unsigned pass = 0; pass < ISR_PASSES_MAX; pass++) {
        uint32_t st = uart_ll_get_intsts_mask(h->hw);
        if (!st)
            break;
        /* Clear before emptying the FIFO, except RXFIFO_FULL. The time-out is an event raised
         * once the line has been idle for RX_TOUT_BITS (217 us at 460800 baud) after a byte: one
         * that comes behind the emptying would have its event wiped by a late clear if something
         * held this handler longer than that, and stay in the FIFO with nothing to announce it.
         * FULL is a level on the FIFO: cleared first it would be raised again until the emptying,
         * a second pass for each, so it is cleared after, and the FIFO is looked at once more
         * because the manuals do not say that the bit keeps a level (R/WTC/SS). What this rests
         * on: the register headers, ESP-IDF's driver and the three technical reference manuals,
         * not a measurement (docs/adr/085, addendum). */
        uart_ll_clr_intsts_mask(h->hw, st & ~UART_INTR_RXFIFO_FULL);

        if (st & RX_EVENTS) {
            osal_critical_enter_isr(&h->lock);
            rx_fill(h);
            osal_critical_exit_isr(&h->lock);
            if (st & UART_INTR_RXFIFO_FULL) {
                uart_ll_clr_intsts_mask(h->hw, UART_INTR_RXFIFO_FULL);
                osal_critical_enter_isr(&h->lock);
                if (!h->rx_stalled && uart_ll_get_rxfifo_len(h->hw) >= RX_FULL_THRESH)
                    rx_fill(h);
                osal_critical_exit_isr(&h->lock);
            }
            bool w = false;
            (void)osal_sem_give_from_isr(h->rx_data, &w);
            woken |= w;
        }
        if (st & UART_INTR_RXFIFO_OVF) {
            /* As ESP-IDF's handler does: what the FIFO still holds is of no use after a loss. */
            osal_critical_enter_isr(&h->lock);
            uart_ll_rxfifo_rst(h->hw);
            osal_critical_exit_isr(&h->lock);
        }
        if (st & UART_INTR_TXFIFO_EMPTY) {
            osal_critical_enter_isr(&h->lock);
            uart_ll_disable_intr_mask(h->hw, UART_INTR_TXFIFO_EMPTY);
            osal_critical_exit_isr(&h->lock);
            bool w = false;
            (void)osal_sem_give_from_isr(h->tx_room, &w);
            woken |= w;
        }
    }

    if (woken)
        osal_yield_from_isr(true);
}

int duneos_hal_uart_read(duneos_hal_uart_t *h, void *buf, size_t len)
{
    uint8_t *dst = buf;
    size_t got = 0;

    while (got < len) {
        size_t n = ring_pop(h, dst + got, len - got);
        if (!n) {
            uint32_t start = osal_uptime_ms();
            for (;;) {
                uint32_t waited = osal_uptime_ms() - start;
                if (waited >= RX_WAIT_MS)
                    break;
                (void)osal_sem_take(h->rx_data, RX_WAIT_MS - waited);
                n = ring_pop(h, dst + got, len - got);
                if (n)
                    break;
            }
        }
        if (!n)
            break;
        got += n;
    }
    return (int)got;
}

int duneos_hal_uart_flush_rx(duneos_hal_uart_t *h)
{
    osal_critical_enter(&h->lock);
    h->rx_head = 0;
    h->rx_cnt = 0;
    uart_ll_rxfifo_rst(h->hw);
    if (h->rx_stalled) {
        h->rx_stalled = false;
        uart_ll_ena_intr_mask(h->hw, RX_EVENTS);
    }
    osal_critical_exit(&h->lock);
    (void)osal_sem_take(h->rx_data, 0);
    return 0;
}

/* ----------------------------------------------------------------- transmit */

static void tx_wait_room(duneos_hal_uart_t *h)
{
    (void)osal_sem_take(h->tx_room, 0);
    osal_critical_enter(&h->lock);
    uart_ll_clr_intsts_mask(h->hw, UART_INTR_TXFIFO_EMPTY);
    uart_ll_ena_intr_mask(h->hw, UART_INTR_TXFIFO_EMPTY);
    osal_critical_exit(&h->lock);
    if (osal_sem_take(h->tx_room, TX_ROOM_POLL_MS) != 0) {
        osal_critical_enter(&h->lock);
        uart_ll_disable_intr_mask(h->hw, UART_INTR_TXFIFO_EMPTY);
        osal_critical_exit(&h->lock);
    }
}

/* The caller holds h->tx_lock. */
static void tx_put(duneos_hal_uart_t *h, const uint8_t *src, size_t len)
{
    while (len) {
        uint32_t room = uart_ll_get_txfifo_len(h->hw);
        if (room) {
            uint32_t n = len < room ? (uint32_t)len : room;
            uart_ll_write_txfifo(h->hw, src, n);
            src += n;
            len -= n;
        }
        if (len)
            tx_wait_room(h);
    }
}

int duneos_hal_uart_write(duneos_hal_uart_t *h, const void *buf, size_t len)
{
    if (len == 0)
        return 0;
    (void)osal_mutex_lock(h->tx_lock);
    tx_put(h, buf, len);
    (void)osal_mutex_unlock(h->tx_lock);
    return (int)len;
}

int duneos_hal_uart_console_write(const void *buf, size_t len)
{
    duneos_hal_uart_t *h = console_enter();
    if (!h)
        return -1;
    const uint8_t *src = buf;
    uint8_t stage[64];
    size_t used = 0;

    (void)osal_mutex_lock(h->tx_lock);
    for (size_t i = 0; i < len; i++) {
        if (used + sizeof(CONSOLE_NL) > sizeof stage) {
            tx_put(h, stage, used);
            used = 0;
        }
        if (src[i] == '\n') {
            memcpy(stage + used, CONSOLE_NL, sizeof(CONSOLE_NL) - 1);
            used += sizeof(CONSOLE_NL) - 1;
        } else {
            stage[used++] = src[i];
        }
    }
    if (used)
        tx_put(h, stage, used);
    (void)osal_mutex_unlock(h->tx_lock);
    console_leave();
    return (int)len;
}

/* ESP-IDF's console file reads stdin by this: a read of fd 0 of a task with no shell takes the
 * bytes from the port's ring under its lock, never from the FIFO behind the interrupt. */
static size_t stdin_convert(duneos_hal_uart_t *h, uint8_t *b, size_t n)
{
#if defined(CONFIG_LIBC_STDIN_LINE_ENDING_LF)
    (void)h; (void)b;
    return n;
#else
    size_t out = 0;
    for (size_t i = 0; i < n; i++) {
        uint8_t c = b[i];
#if defined(CONFIG_LIBC_STDIN_LINE_ENDING_CRLF)
        if (c == '\n' && h->skip_lf) {
            h->skip_lf = false;
            continue;
        }
        h->skip_lf = c == '\r';
#endif
        b[out++] = c == '\r' ? '\n' : c;
    }
#if !defined(CONFIG_LIBC_STDIN_LINE_ENDING_CRLF)
    (void)h;
#endif
    return out;
#endif
}

int duneos_hal_uart_console_read(void *buf, size_t len, bool nonblock)
{
    duneos_hal_uart_t *h = console_enter();
    if (!h)
        return -1;
    int rc;
    if (len == 0) {
        rc = 0;
        goto out;
    }
    for (;;) {
        size_t n = ring_pop(h, buf, len);
        if (n) {
            n = stdin_convert(h, buf, n);
            if (n) {
                rc = (int)n;
                break;
            }
            continue;
        }
        if (nonblock) {
            errno = EWOULDBLOCK;
            rc = -1;
            break;
        }
        (void)osal_sem_take(h->rx_data, RX_WAIT_MS);
        if (__atomic_load_n(&s_console, __ATOMIC_ACQUIRE) != h) {
            errno = ENODEV;
            rc = -1;
            break;
        }
    }
out:
    console_leave();
    return rc;
}

/* The console port can go away under a task (deinit), so a task that serves it stays counted in
 * s_console_users. Any other port is served as it stands: its owner outlives the call. */
static bool serves_console(duneos_hal_uart_t *h)
{
    duneos_hal_uart_t *c = console_enter();
    if (c == h && c)
        return true;
    if (c)
        console_leave();
    return false;
}

int duneos_hal_uart_wait(duneos_hal_uart_t *h, uint32_t timeout_ms)
{
    bool counted = serves_console(h);
    int rc;
    uint32_t start = osal_uptime_ms();
    for (;;) {
        osal_critical_enter(&h->lock);
        bool have = h->rx_cnt != 0;
        osal_critical_exit(&h->lock);
        if (have) {
            (void)osal_sem_give(h->rx_data);
            rc = 1;
            break;
        }
        uint32_t waited = osal_uptime_ms() - start;
        if (waited >= timeout_ms) {
            rc = 0;
            break;
        }
        (void)osal_sem_take(h->rx_data, timeout_ms - waited < RX_WAIT_MS ? timeout_ms - waited : RX_WAIT_MS);
        if (counted && __atomic_load_n(&s_console, __ATOMIC_ACQUIRE) != h) {
            errno = ENODEV;
            rc = -1;
            break;
        }
    }
    if (counted)
        console_leave();
    return rc;
}

int duneos_hal_uart_take(duneos_hal_uart_t *h, void *buf, size_t len)
{
    bool counted = serves_console(h);
    int n = (int)ring_pop(h, buf, len);
    if (counted)
        console_leave();
    return n;
}

int duneos_hal_uart_console_wait(uint32_t timeout_ms)
{
    duneos_hal_uart_t *h = __atomic_load_n(&s_console, __ATOMIC_ACQUIRE);
    if (!h) {
        errno = ENODEV;
        return -1;
    }
    return duneos_hal_uart_wait(h, timeout_ms);
}

/* The FIFO and the shifter are both empty. The status word follows the FIFO by a few APB cycles,
 * so an idle seen once is checked again 2 us later (ESP-IDF's uart_wait_tx_done waits the same). */
static bool tx_idle(const duneos_hal_uart_t *h)
{
    if (!uart_ll_is_tx_idle(h->hw))
        return false;
    esp_rom_delay_us(2);
    return uart_ll_is_tx_idle(h->hw);
}

static int tx_idle_wait(const duneos_hal_uart_t *h, uint32_t timeout_ms)
{
    uint32_t start = osal_uptime_ms();
    while (!tx_idle(h)) {
        if (osal_uptime_ms() - start >= timeout_ms)
            return -ETIMEDOUT;
        osal_delay_ms(1);
    }
    return 0;
}

int duneos_hal_uart_drain(duneos_hal_uart_t *h, uint32_t timeout_ms)
{
    uint32_t start = osal_uptime_ms();
    if (osal_mutex_lock_timeout(h->tx_lock, timeout_ms) != 0) {
        errno = ETIMEDOUT;
        return -1;
    }
    uint32_t spent = osal_uptime_ms() - start;
    int rc = tx_idle_wait(h, spent < timeout_ms ? timeout_ms - spent : 0);
    (void)osal_mutex_unlock(h->tx_lock);
    if (rc != 0) {
        errno = ETIMEDOUT;
        return -1;
    }
    return 0;
}

/* --------------------------------------------------------------------- line */

static bool baud_apply(uart_dev_t *hw, uint32_t sclk_hz, uint32_t baud)
{
    bool ok = false;
    if (sclk_hz == 0)
        return false;
    LL_PERIPH_ATOMIC() {
        ok = uart_ll_set_baudrate(hw, baud, sclk_hz);
    }
    return ok;
}

int duneos_hal_uart_configure(duneos_hal_uart_t *h, const duneos_hal_uart_line_t *line)
{
    /* No board routes RTS/CTS to a UART, and enabling the flow control on an
     * unrouted pin would stall the transmitter on a floating CTS. */
    if (line->rts_cts) { errno = EINVAL; return -1; }

    static const uart_word_length_t k_bits[] = {
        [5] = UART_DATA_5_BITS, [6] = UART_DATA_6_BITS,
        [7] = UART_DATA_7_BITS, [8] = UART_DATA_8_BITS,
    };
    if (line->data_bits < 5 || line->data_bits > 8 ||
        line->stop_bits < 1 || line->stop_bits > 2) {
        errno = EINVAL;
        return -1;
    }

    uart_parity_t parity = UART_PARITY_DISABLE;
    if (line->parity == DUNEOS_HAL_UART_PARITY_EVEN) parity = UART_PARITY_EVEN;
    if (line->parity == DUNEOS_HAL_UART_PARITY_ODD)  parity = UART_PARITY_ODD;

    soc_module_clk_t src;
    uart_ll_get_sclk(h->hw, &src);
    uint32_t hz = ll_clk_src_hz((int)src, false);

    osal_critical_enter(&h->lock);
    bool ok = baud_apply(h->hw, hz, line->baud_rate);
    if (ok) {
        uart_ll_set_data_bit_num(h->hw, k_bits[line->data_bits]);
        uart_ll_set_parity(h->hw, parity);
        uart_ll_set_stop_bits(h->hw, line->stop_bits == 2 ? UART_STOP_BITS_2 : UART_STOP_BITS_1);
    }
    osal_critical_exit(&h->lock);
    if (!ok) { errno = EIO; return -1; }
    return 0;
}

/* --------------------------------------------------------------------- pins */

static void pad_reserve(int pin)
{
    if (esp_gpio_reserve(BIT64(pin)) & BIT64(pin))
        klog_w(TAG, "GPIO%d was already reserved by another driver", pin);
}

/* The chip's own pad for a signal goes through the IO MUX, as ESP-IDF's driver does: the console
 * port's pads are already there, and taking them over must not glitch the line. Any other pad
 * goes through the GPIO matrix. */
static void pin_tx(int port, int pin)
{
    const uart_periph_sig_t *p = &uart_periph_signal[port].pins[SOC_UART_PERIPH_SIGNAL_TX];
    if (p->iomux_func != -1 && p->default_gpio == pin) {
        ll_pad_iomux_out(pin, p->iomux_func);
        pad_reserve(pin);
    } else {
        ll_gpio_route_out(pin, p->signal);
    }
}

static void pin_rx(int port, int pin)
{
    const uart_periph_sig_t *p = &uart_periph_signal[port].pins[SOC_UART_PERIPH_SIGNAL_RX];
    if (p->iomux_func != -1 && p->default_gpio == pin) {
        ll_pad_iomux_in(pin, p->iomux_func, p->signal);
        pad_reserve(pin);
    } else {
        gpio_matrix_input((gpio_num_t)pin, p->signal, false);
    }
}

static void pins_release(const duneos_hal_uart_t *h)
{
    gpio_dev_t *gpio = GPIO_LL_GET_HW(0);
    if (h->tx_pin >= 0) {
        gpio_ll_output_disable(gpio, (uint32_t)h->tx_pin);
        gpio_ll_set_output_enable_ctrl(gpio, (uint8_t)h->tx_pin, false, false);
        ll_pad_func_sel(gpio, h->tx_pin, PIN_FUNC_GPIO);
        ll_gpio_release(h->tx_pin);
    }
    if (h->rx_pin >= 0) {
        esp_rom_gpio_connect_in_signal(GPIO_MATRIX_CONST_ONE_INPUT,
                                       UART_PERIPH_SIGNAL(h->port, SOC_UART_PERIPH_SIGNAL_RX), false);
        ll_gpio_release(h->rx_pin);
    }
}

/* ------------------------------------------------------------ init, deinit */

static bool hw_up(duneos_hal_uart_t *h, const duneos_hal_uart_config_t *cfg)
{
    uart_dev_t *hw = h->hw;
    int src = (int)UART_SCLK_DEFAULT;

    if (!ll_clk_src_enable(src))
        return false;
    h->clk_src = src;

    LL_PERIPH_ATOMIC() {
        uart_ll_enable_bus_clock((uart_port_t)h->port, true);
    }
    uart_ll_mem_set_low_power_mode((uart_port_t)h->port, UART_LL_MEM_LP_MODE_SHUT_DOWN);
    uart_ll_mem_power_by_pmu((uart_port_t)h->port);

    /* The console port is running: its pads, clock and registers are in use, so the output in
     * flight is finished at the old rate before the divider changes, and nothing is reset. */
    if (h->console) {
        soc_module_clk_t old;
        uart_ll_get_sclk(hw, &old);
        h->old_src = (int)old;
        h->old_baud = uart_ll_get_baudrate(hw, ll_clk_src_hz((int)old, false));
        (void)tx_idle_wait(h, TAKEOVER_DRAIN_MS);
    } else {
        /* A RX pad left floating while the block is reset would raise a false break. */
        if (cfg->rx_pin < 0)
            esp_rom_gpio_connect_in_signal(GPIO_MATRIX_CONST_ONE_INPUT,
                                           UART_PERIPH_SIGNAL(h->port, SOC_UART_PERIPH_SIGNAL_RX), false);
        LL_PERIPH_ATOMIC() {
            uart_ll_reset_register((uart_port_t)h->port);
        }
        LL_PERIPH_ATOMIC() {
            uart_ll_sclk_enable(hw);
        }
    }

    uart_ll_disable_intr_mask(hw, UART_LL_INTR_MASK);
    uart_ll_clr_intsts_mask(hw, UART_LL_INTR_MASK);

    if (!baud_apply(hw, ll_clk_src_hz(src, false), cfg->baud_rate))
        return false;
    LL_PERIPH_ATOMIC() {
        uart_ll_set_sclk(hw, (soc_module_clk_t)src);
    }

    uart_ll_set_mode(hw, UART_MODE_UART);
    uart_ll_set_parity(hw, UART_PARITY_DISABLE);
    uart_ll_set_data_bit_num(hw, UART_DATA_8_BITS);
    uart_ll_set_stop_bits(hw, UART_STOP_BITS_1);
    uart_ll_set_tx_idle_num(hw, 0);
    uart_ll_set_hw_flow_ctrl(hw, UART_HW_FLOWCTRL_DISABLE, 100);

    /* Bytes that arrived before the driver: left over from a reset in the middle of a transfer. */
    uart_ll_rxfifo_rst(hw);
    uart_ll_set_rx_tout(hw, RX_TOUT_BITS);
    uart_ll_set_rxfifo_full_thr(hw, RX_FULL_THRESH);
    uart_ll_set_txfifo_empty_thr(hw, TX_EMPTY_THRESH);

    /* Before any pad is touched: a refusal leaves the pads as they were. */
    if (ll_intr_alloc(uart_periph_signal[h->port].irq, 0, uart_isr, h, &h->intr) != ESP_OK)
        return false;

    if (cfg->tx_pin >= 0) {
        pin_tx(h->port, cfg->tx_pin);
        h->tx_pin = (int8_t)cfg->tx_pin;
    }
    if (cfg->rx_pin >= 0) {
        pin_rx(h->port, cfg->rx_pin);
        h->rx_pin = (int8_t)cfg->rx_pin;
    }
    osal_critical_enter(&h->lock);
    uart_ll_clr_intsts_mask(hw, UART_LL_INTR_MASK);
    uart_ll_ena_intr_mask(hw, INTR_ENABLED);
    osal_critical_exit(&h->lock);
    h->intr_up_ok = true;
    return true;
}

static void hw_down(duneos_hal_uart_t *h)
{
    if (h->intr) {
        osal_critical_enter(&h->lock);
        uart_ll_disable_intr_mask(h->hw, UART_LL_INTR_MASK);
        osal_critical_exit(&h->lock);
        (void)ll_intr_free(h->intr);
        h->intr = NULL;
    }
    /* The console port keeps its pads, its clock and its gate: ESP-IDF's console is still on it. */
    if (h->console) {
        if (h->old_baud && !h->intr_up_ok) {
            (void)baud_apply(h->hw, ll_clk_src_hz(h->old_src, false), h->old_baud);
            LL_PERIPH_ATOMIC() {
                uart_ll_set_sclk(h->hw, (soc_module_clk_t)h->old_src);
            }
        }
    } else {
        pins_release(h);
        LL_PERIPH_ATOMIC() {
            uart_ll_sclk_disable(h->hw);
        }
        LL_PERIPH_ATOMIC() {
            uart_ll_enable_bus_clock((uart_port_t)h->port, false);
        }
        if (h->clk_src)
            ll_clk_src_disable(h->clk_src);
    }
}

static void state_free(duneos_hal_uart_t *h)
{
    if (h->tx_lock) osal_mutex_destroy(h->tx_lock);
    if (h->tx_room) osal_sem_destroy(h->tx_room);
    if (h->rx_data) osal_sem_destroy(h->rx_data);
    free(h);
}

duneos_hal_uart_t *duneos_hal_uart_init(const duneos_hal_uart_config_t *cfg)
{
    if (cfg->port < 0 || cfg->port >= SOC_UART_HP_NUM ||
        (cfg->tx_pin >= 0 && !GPIO_IS_VALID_OUTPUT_GPIO(cfg->tx_pin)) ||
        (cfg->rx_pin >= 0 && !GPIO_IS_VALID_GPIO(cfg->rx_pin))) {
        klog_e(TAG, "port=%d tx=%d rx=%d: not a UART of this chip", cfg->port, cfg->tx_pin, cfg->rx_pin);
        errno = EINVAL;
        return NULL;
    }

    size_t rx_buf = cfg->rx_buf_size ? cfg->rx_buf_size : DEFAULT_RX_BUF_SIZE;
    if (rx_buf <= UART_LL_FIFO_DEF_LEN || rx_buf > UINT16_MAX) {
        klog_e(TAG, "port=%d rx buffer of %u B: not above the %u B FIFO", cfg->port,
               (unsigned)rx_buf, (unsigned)UART_LL_FIFO_DEF_LEN);
        errno = EINVAL;
        return NULL;
    }

    duneos_hal_uart_t *h = calloc(1, sizeof(*h) + rx_buf);
    if (!h) { errno = ENOMEM; return NULL; }
    h->hw = UART_LL_GET_HW(cfg->port);
    h->port = (uint8_t)cfg->port;
    h->rx_cap = (uint16_t)rx_buf;
    h->tx_pin = -1;
    h->rx_pin = -1;
    h->lock = (osal_spinlock_t)OSAL_SPINLOCK_INIT;
    h->console = cfg->port == CONFIG_ESP_CONSOLE_UART_NUM;
    h->tx_lock = osal_mutex_create();
    h->tx_room = osal_sem_create_binary();
    h->rx_data = osal_sem_create_binary();
    if (!h->tx_lock || !h->tx_room || !h->rx_data) {
        state_free(h);
        errno = ENOMEM;
        return NULL;
    }

    if (!hw_up(h, cfg)) {
        klog_e(TAG, "UART%d: bring-up failed (baud=%lu)", cfg->port, (unsigned long)cfg->baud_rate);
        hw_down(h);
        state_free(h);
        errno = EIO;
        return NULL;
    }

    if (cfg->use_as_console && h->console)
        __atomic_store_n(&s_console, h, __ATOMIC_RELEASE);

    klog_i(TAG, "UART%d ready TX=%d RX=%d baud=%lu",
           cfg->port, cfg->tx_pin, cfg->rx_pin, (unsigned long)cfg->baud_rate);
    return h;
}

void duneos_hal_uart_deinit(duneos_hal_uart_t *h)
{
    if (!h) return;
    if (__atomic_load_n(&s_console, __ATOMIC_ACQUIRE) == h) {
        __atomic_store_n(&s_console, NULL, __ATOMIC_RELEASE);
        /* Tasks already inside a console call hold this handle: each sees the port gone within
         * one RX_WAIT_MS slice. Wait for all of them before the semaphores and the structure go. */
        while (__atomic_load_n(&s_console_users, __ATOMIC_ACQUIRE) != 0)
            osal_delay_ms(1);
    }
    /* A writer in the middle of a write holds the lock: wait for it. */
    (void)osal_mutex_lock(h->tx_lock);
    (void)osal_mutex_unlock(h->tx_lock);
    hw_down(h);
    state_free(h);
}
