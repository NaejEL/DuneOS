#pragma once

/* A register-level model of one UART block, enough for hal_uart.c's use of hal/uart_ll.h: a
 * 128-byte receive FIFO, a 128-byte transmit FIFO, a raw/enable interrupt pair with the level
 * semantics of the real block (FULL and TXFIFO_EMPTY stay raw while their condition holds; TOUT is
 * an event: clearing its raw bit does not cancel the one a later byte is about to raise),
 * a divider, and a "wire" that records every byte sent with the divider in force at that moment.
 * Everything is in the test's one translation unit; uart_model_* is what the test drives. */

#include <pthread.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

typedef int uart_port_t;
typedef int soc_module_clk_t;
typedef enum { UART_DATA_5_BITS, UART_DATA_6_BITS, UART_DATA_7_BITS, UART_DATA_8_BITS } uart_word_length_t;
typedef enum { UART_PARITY_DISABLE, UART_PARITY_EVEN, UART_PARITY_ODD } uart_parity_t;
typedef enum { UART_STOP_BITS_1 = 1, UART_STOP_BITS_1_5, UART_STOP_BITS_2 } uart_stop_bits_t;
typedef enum { UART_MODE_UART } uart_mode_t;
typedef enum { UART_HW_FLOWCTRL_DISABLE } uart_hw_flowcontrol_t;
typedef enum { UART_LL_MEM_LP_MODE_SHUT_DOWN } uart_ll_mem_lp_mode_t;

#define UART_SCLK_DEFAULT 1
#define UART_LL_FIFO_DEF_LEN 128
#define UART_INTR_RXFIFO_FULL  (1u << 0)
#define UART_INTR_TXFIFO_EMPTY (1u << 1)
#define UART_INTR_PARITY_ERR   (1u << 2)
#define UART_INTR_FRAM_ERR     (1u << 3)
#define UART_INTR_RXFIFO_OVF   (1u << 4)
#define UART_INTR_BRK_DET      (1u << 7)
#define UART_INTR_RXFIFO_TOUT  (1u << 8)
#define UART_LL_INTR_MASK      0x1ffffu

#define MODEL_WIRE_MAX 65536

typedef struct {
    uint8_t  rx[UART_LL_FIFO_DEF_LEN];
    unsigned rx_n;
    uint8_t  tx[UART_LL_FIFO_DEF_LEN];
    unsigned tx_n;
    uint32_t raw, ena;
    bool     tout_pending;
    unsigned rx_full_thr, tx_empty_thr, rx_tout;
    uint32_t div, sclk_hz;
    bool     shifter, glitch_used;
    uint8_t  pend;
    int      shift_wait, shift_extra;
    int      sclk, bits, parity, stop;
    bool     bus_clock, sclk_on, stuck_tx;
    unsigned wire_cap, tx_empty_enabled;
    bool     full_sticky; /* a clear of FULL does nothing while the FIFO holds the threshold */
    unsigned full_passes; /* times the handler found FULL raised */
    bool     full_edge;   /* FULL is raised by the crossing only, not kept as a level */
    /* called once, right after the driver has read the FIFO: the test puts a byte behind it */
    void (*after_read)(void *);
    /* counters */
    unsigned resets, rxfifo_rsts, rx_overflows, tx_overruns, ena_writes, rx_reads;
    /* the wire */
    uint8_t  wire[MODEL_WIRE_MAX];
    uint32_t wire_baud[MODEL_WIRE_MAX];
    unsigned wire_n;
    /* the interrupt controller */
    void (*isr)(void *);
    void *isr_arg;
    unsigned isr_calls;
    pthread_mutex_t m;
} uart_dev_t;

extern uart_dev_t g_uart[3];
#define UART_LL_GET_HW(n) (&g_uart[(n)])

static inline void model_update(uart_dev_t *u)
{
    if (!u->full_edge && u->rx_n >= u->rx_full_thr) u->raw |= UART_INTR_RXFIFO_FULL;
    if (u->tout_pending && u->rx_n) { u->raw |= UART_INTR_RXFIFO_TOUT; u->tout_pending = false; }
    if (u->tx_n <= u->tx_empty_thr) u->raw |= UART_INTR_TXFIFO_EMPTY;
}

#define LK(u) pthread_mutex_lock(&(u)->m)
#define UK(u) pthread_mutex_unlock(&(u)->m)

static inline void uart_ll_enable_bus_clock(uart_port_t p, bool en) { g_uart[p].bus_clock = en; }
static inline void uart_ll_mem_set_low_power_mode(uart_port_t p, uart_ll_mem_lp_mode_t m) { (void)p; (void)m; }
static inline void uart_ll_mem_power_by_pmu(uart_port_t p) { (void)p; }
static inline void uart_ll_reset_register(uart_port_t p)
{
    uart_dev_t *u = &g_uart[p];
    LK(u);
    u->resets++;
    u->rx_n = u->tx_n = 0;
    u->raw = u->ena = 0;
    u->tout_pending = false;
    UK(u);
}
static inline void uart_ll_sclk_enable(uart_dev_t *u) { u->sclk_on = true; }
static inline void uart_ll_sclk_disable(uart_dev_t *u) { u->sclk_on = false; }
static inline void uart_ll_set_sclk(uart_dev_t *u, soc_module_clk_t s) { u->sclk = s; }
static inline void uart_ll_get_sclk(uart_dev_t *u, soc_module_clk_t *s) { *s = u->sclk; }
/* The clock the block really runs from, per source: what a divider is worth only against it. */
static inline uint32_t uart_model_true_hz(int src) { return src == 1 ? 80000000u : src == 2 ? 40000000u : 0u; }
static inline uint32_t uart_model_baud(uart_dev_t *u)
{
    uint32_t hz = uart_model_true_hz(u->sclk);
    return (hz && u->div) ? hz / u->div : 0;
}
static inline bool uart_ll_set_baudrate(uart_dev_t *u, uint32_t baud, uint32_t hz)
{
    if (!baud || hz / baud < 16 || hz / baud > 0xfffff) return false;
    LK(u); u->div = hz / baud; u->sclk_hz = hz; UK(u);
    return true;
}
static inline uint32_t uart_ll_get_baudrate(uart_dev_t *u, uint32_t hz) { return u->div ? hz / u->div : 0; }
static inline void uart_ll_set_mode(uart_dev_t *u, uart_mode_t m) { (void)u; (void)m; }
static inline void uart_ll_set_parity(uart_dev_t *u, uart_parity_t p) { u->parity = p; }
static inline void uart_ll_get_parity(uart_dev_t *u, uart_parity_t *p) { *p = u->parity; }
static inline void uart_ll_set_data_bit_num(uart_dev_t *u, uart_word_length_t b) { u->bits = b; }
static inline void uart_ll_get_data_bit_num(uart_dev_t *u, uart_word_length_t *b) { *b = u->bits; }
static inline void uart_ll_set_stop_bits(uart_dev_t *u, uart_stop_bits_t s) { u->stop = s; }
static inline void uart_ll_get_stop_bits(uart_dev_t *u, uart_stop_bits_t *s) { *s = u->stop; }
static inline void uart_ll_set_tx_idle_num(uart_dev_t *u, uint32_t n) { (void)u; (void)n; }
static inline void uart_ll_set_hw_flow_ctrl(uart_dev_t *u, uart_hw_flowcontrol_t f, uint8_t t) { (void)u; (void)f; (void)t; }
static inline void uart_ll_set_rx_tout(uart_dev_t *u, uint16_t t) { u->rx_tout = t; }
static inline uint32_t uart_ll_get_rx_tout_thr(uart_dev_t *u) { return u->rx_tout; }
static inline void uart_ll_set_rxfifo_full_thr(uart_dev_t *u, uint16_t t) { u->rx_full_thr = t; }
static inline void uart_ll_set_txfifo_empty_thr(uart_dev_t *u, uint16_t t) { u->tx_empty_thr = t; }

static inline void uart_ll_ena_intr_mask(uart_dev_t *u, uint32_t m)
{
    LK(u);
    u->ena |= m;
    u->ena_writes++;
    if (m & UART_INTR_TXFIFO_EMPTY) u->tx_empty_enabled++;
    UK(u);
}
static inline void uart_ll_disable_intr_mask(uart_dev_t *u, uint32_t m) { LK(u); u->ena &= ~m; u->ena_writes++; UK(u); }
static inline uint32_t uart_ll_get_intsts_mask(uart_dev_t *u)
{
    LK(u);
    model_update(u);
    uint32_t s = u->raw & u->ena;
    if (s & UART_INTR_RXFIFO_FULL) u->full_passes++;
    UK(u);
    return s;
}
static inline void uart_ll_clr_intsts_mask(uart_dev_t *u, uint32_t m)
{
    LK(u);
    if (u->full_sticky && u->rx_n >= u->rx_full_thr) m &= ~UART_INTR_RXFIFO_FULL;
    u->raw &= ~m;
    UK(u);
}
static inline uint32_t uart_ll_get_rxfifo_len(uart_dev_t *u) { LK(u); uint32_t n = u->rx_n; UK(u); return n; }
static inline uint32_t uart_ll_get_txfifo_len(uart_dev_t *u) { LK(u); uint32_t n = UART_LL_FIFO_DEF_LEN - u->tx_n; UK(u); return n; }
static inline void uart_ll_read_rxfifo(uart_dev_t *u, uint8_t *buf, uint32_t n)
{
    LK(u);
    if (n > u->rx_n) n = u->rx_n;
    memcpy(buf, u->rx, n);
    memmove(u->rx, u->rx + n, u->rx_n - n);
    u->rx_n -= n;
    u->rx_reads += n;
    void (*hook)(void *) = u->after_read;
    u->after_read = NULL;
    UK(u);
    if (hook)
        hook(u);
}
static inline void uart_ll_write_txfifo(uart_dev_t *u, const uint8_t *buf, uint32_t n)
{
    LK(u);
    for (uint32_t i = 0; i < n; i++) {
        if (u->tx_n >= UART_LL_FIFO_DEF_LEN) { u->tx_overruns++; continue; }
        u->tx[u->tx_n++] = buf[i];
    }
    UK(u);
}
static inline void uart_ll_rxfifo_rst(uart_dev_t *u) { LK(u); u->rx_n = 0; u->rxfifo_rsts++; UK(u); }
/* The status word follows the FIFO: once the FIFO is empty the last byte is still in the shifter,
 * and the first read of the status says idle anyway; the next ones say the truth. */
static inline bool uart_ll_is_tx_idle(uart_dev_t *u)
{
    LK(u);
    bool r;
    if (u->tx_n) r = false;
    else if (!u->shifter) r = true;
    else if (!u->glitch_used) { u->glitch_used = true; r = true; }
    else r = false;
    UK(u);
    return r;
}

/* ---- what the test drives ---- */
/* The wire moves up to n bytes: each is logged with the divider in force now. */
static inline void model_wire_log(uart_dev_t *u, uint8_t b)
{
    if (u->wire_n < MODEL_WIRE_MAX) {
        u->wire[u->wire_n] = b;
        u->wire_baud[u->wire_n++] = uart_model_baud(u);
    }
}

/* The last byte stays in the shifter until a status read has seen it there (the first read says
 * idle all the same, the next ones the truth) or, when nobody looks, for 20 passes more.
 * The wire is one serial line: a byte leaves it only after the one before it. The last byte of a
 * burst lingers in the shifter (the status word says so), and whatever follows it waits for it. */
static inline unsigned uart_model_wire_step(uart_dev_t *u, unsigned n)
{
    unsigned moved = 0;
    LK(u);
    if (!u->stuck_tx) {
        if (u->shifter && --u->shift_wait <= 0 && (u->glitch_used || --u->shift_extra <= 0)) {
            model_wire_log(u, u->pend);
            u->shifter = false;
            u->glitch_used = false;
        }
        while (moved < n && u->tx_n && !(u->wire_cap && u->wire_n >= u->wire_cap)) {
            if (u->shifter) {
                model_wire_log(u, u->pend);
                u->shifter = false;
                u->glitch_used = false;
            }
            uint8_t b = u->tx[0];
            memmove(u->tx, u->tx + 1, --u->tx_n);
            moved++;
            if (!u->tx_n) {
                u->pend = b;
                u->shifter = true;
                u->shift_wait = 2;
                u->shift_extra = 20;
            } else {
                model_wire_log(u, b);
            }
        }
    }
    UK(u);
    return moved;
}
/* n bytes arrive at the pin. A byte into a full FIFO is lost and raises OVF. */
static inline void uart_model_rx_feed(uart_dev_t *u, const uint8_t *b, unsigned n)
{
    LK(u);
    for (unsigned i = 0; i < n; i++) {
        if (u->rx_n >= UART_LL_FIFO_DEF_LEN) { u->raw |= UART_INTR_RXFIFO_OVF; u->rx_overflows++; continue; }
        u->rx[u->rx_n++] = b[i];
        if (u->full_edge && u->rx_n == u->rx_full_thr) u->raw |= UART_INTR_RXFIFO_FULL;
    }
    u->tout_pending = true;
    UK(u);
}
static inline void uart_model_raise(uart_dev_t *u, uint32_t m) { LK(u); u->raw |= m; UK(u); }
