/* The two PL011 UARTs (datasheet 12.1): receive by interrupt into a ring, send by filling the FIFO. */
#include "duneos/hal_uart.h"

#include <errno.h>
#include <stdlib.h>

#include "duneos/hal_gpio.h"
#include "duneos/osal.h"
#include "kernel_irq.h"
#include "rp2350_hal.h"

#include "hardware/clocks.h"
#include "hardware/regs/addressmap.h"
#include "hardware/regs/intctrl.h"
#include "hardware/regs/resets.h"
#include "hardware/regs/uart.h"

#define PORTS        2u
#define RING         256u    /* a power of two */
#define FUNCSEL_UART 2u
#define READ_WAIT_MS 100u

struct duneos_hal_uart {
    uintptr_t         base;
    osal_mutex_t      tx;
    osal_sem_t        rx;
    osal_spinlock_t   mux;
    volatile uint32_t head, tail;
    uint8_t           ring[RING];
};

static struct duneos_hal_uart *s_port[PORTS];

#define REG(h, r) RP2350_REG((h)->base + UART_UART##r##_OFFSET)

static void rx_irq(struct duneos_hal_uart *h)
{
    osal_critical_enter(&h->mux);
    REG(h, ICR) = 0x7FFu;
    while (!(REG(h, FR) & UART_UARTFR_RXFE_BITS)) {
        uint8_t c = (uint8_t)REG(h, DR);
        if (h->head - h->tail < RING) h->ring[h->head++ % RING] = c;
    }
    osal_critical_exit(&h->mux);
    osal_sem_give_from_isr(h->rx, NULL);
}

static void irq0(void) { rx_irq(s_port[0]); }
static void irq1(void) { rx_irq(s_port[1]); }

int duneos_hal_uart_configure(duneos_hal_uart_t *h, const duneos_hal_uart_line_t *line)
{
    uint32_t clk = clock_get_hz(clk_peri);
    if (line->rts_cts || line->data_bits < 5 || line->data_bits > 8 || !line->baud_rate
        || line->baud_rate > clk / 16u) {
        errno = EINVAL;
        return -1;
    }
    duneos_hal_uart_drain(h, 100);
    uint32_t div = (uint32_t)(((uint64_t)clk * 8u) / line->baud_rate);   /* 1/128 steps */
    uint32_t whole = div >> 7, frac = ((div & 0x7Fu) + 1u) / 2u;
    if (whole > 0xFFFFu) {
        errno = EINVAL;
        return -1;
    }
    uint32_t lcr = (uint32_t)(line->data_bits - 5) << UART_UARTLCR_H_WLEN_LSB | UART_UARTLCR_H_FEN_BITS
                   | (line->stop_bits == 2 ? UART_UARTLCR_H_STP2_BITS : 0u)
                   | (line->parity != DUNEOS_HAL_UART_PARITY_NONE ? UART_UARTLCR_H_PEN_BITS : 0u)
                   | (line->parity == DUNEOS_HAL_UART_PARITY_EVEN ? UART_UARTLCR_H_EPS_BITS : 0u);
    REG(h, CR) = 0;
    REG(h, IBRD) = whole;
    REG(h, FBRD) = frac;
    REG(h, LCR_H) = lcr;    /* also latches the divisor */
    REG(h, CR) = UART_UARTCR_UARTEN_BITS | UART_UARTCR_TXE_BITS | UART_UARTCR_RXE_BITS;
    return 0;
}

duneos_hal_uart_t *duneos_hal_uart_init(const duneos_hal_uart_config_t *cfg)
{
    if (!cfg || cfg->port < 0 || cfg->port >= (int)PORTS || s_port[cfg->port]) {
        errno = EINVAL;
        return NULL;
    }
    struct duneos_hal_uart *h = osal_mem_aligned_alloc(16, sizeof(*h), OSAL_MEM_INTERNAL);
    osal_mutex_t tx = osal_mutex_create();
    osal_sem_t rx = osal_sem_create_binary();
    if (!h || !tx || !rx) {
        osal_mem_free(h);
        osal_mutex_destroy(tx);
        osal_sem_destroy(rx);
        errno = ENOMEM;
        return NULL;
    }
    h->base = cfg->port ? UART1_BASE : UART0_BASE;
    h->tx = tx;
    h->rx = rx;
    h->mux = (osal_spinlock_t)OSAL_SPINLOCK_INIT;
    h->head = h->tail = 0;
    rp2350_unreset(cfg->port ? RESETS_RESET_UART1_BITS : RESETS_RESET_UART0_BITS);
    const duneos_hal_uart_line_t line = { .baud_rate = cfg->baud_rate, .data_bits = 8, .stop_bits = 1 };
    if (duneos_hal_uart_configure(h, &line) != 0) {
        duneos_hal_uart_deinit(h);
        return NULL;
    }
    if (cfg->tx_pin >= 0) (void)rp2350_gpio_function((unsigned)cfg->tx_pin, FUNCSEL_UART);
    if (cfg->rx_pin >= 0) {
        /* Held at the idle level when nothing is connected, or noise would read as characters. */
        (void)duneos_hal_gpio_set_pull(cfg->rx_pin, DUNEOS_GPIO_PULL_UP);
        (void)rp2350_gpio_function((unsigned)cfg->rx_pin, FUNCSEL_UART);
    }
    s_port[cfg->port] = h;
    REG(h, IFLS) = 0;       /* an interrupt every two characters, or after a pause of 32 bits */
    REG(h, IMSC) = UART_UARTIMSC_RXIM_BITS | UART_UARTIMSC_RTIM_BITS;
    kernel_irq_attach(cfg->port ? UART1_IRQ : UART0_IRQ, cfg->port ? irq1 : irq0);
    return h;
}

void duneos_hal_uart_deinit(duneos_hal_uart_t *h)
{
    if (!h) return;
    REG(h, IMSC) = 0;
    REG(h, CR) = 0;
    for (unsigned i = 0; i < PORTS; i++)
        if (s_port[i] == h) s_port[i] = NULL;
    osal_mutex_destroy(h->tx);
    osal_sem_destroy(h->rx);
    osal_mem_free(h);
}

int duneos_hal_uart_take(duneos_hal_uart_t *h, void *buf, size_t len)
{
    uint8_t *out = buf;
    size_t n = 0;
    osal_critical_enter(&h->mux);
    while (n < len && h->tail != h->head) out[n++] = h->ring[h->tail++ % RING];
    osal_critical_exit(&h->mux);
    return (int)n;
}

int duneos_hal_uart_wait(duneos_hal_uart_t *h, uint32_t timeout_ms)
{
    if (h->tail == h->head) (void)osal_sem_take(h->rx, timeout_ms);
    return h->tail != h->head;
}

int duneos_hal_uart_read(duneos_hal_uart_t *h, void *buf, size_t len)
{
    if (!len || !duneos_hal_uart_wait(h, READ_WAIT_MS)) return 0;
    return duneos_hal_uart_take(h, buf, len);
}

int duneos_hal_uart_write(duneos_hal_uart_t *h, const void *buf, size_t len)
{
    const uint8_t *p = buf;
    osal_mutex_lock(h->tx);
    for (size_t i = 0; i < len; i++) {
        while (REG(h, FR) & UART_UARTFR_TXFF_BITS) osal_delay_ms(1);
        REG(h, DR) = p[i];
    }
    osal_mutex_unlock(h->tx);
    return (int)len;
}

int duneos_hal_uart_flush_rx(duneos_hal_uart_t *h)
{
    osal_critical_enter(&h->mux);
    h->tail = h->head;
    osal_critical_exit(&h->mux);
    return 0;
}

int duneos_hal_uart_drain(duneos_hal_uart_t *h, uint32_t timeout_ms)
{
    while (REG(h, FR) & UART_UARTFR_BUSY_BITS) {
        if (!timeout_ms--) {
            errno = ETIMEDOUT;
            return -1;
        }
        osal_delay_ms(1);
    }
    return 0;
}

/* The console of this platform is USB: no UART carries it. */
int duneos_hal_uart_console_write(const void *buf, size_t len)
{
    (void)buf;
    (void)len;
    errno = ENODEV;
    return -1;
}

int duneos_hal_uart_console_read(void *buf, size_t len, bool nonblock)
{
    (void)nonblock;
    return duneos_hal_uart_console_write(buf, len);
}

int duneos_hal_uart_console_wait(uint32_t timeout_ms)
{
    (void)timeout_ms;
    errno = ENODEV;
    return -1;
}
