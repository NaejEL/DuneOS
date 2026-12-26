/* The two PL022 SPI blocks (datasheet 12.3): short transfers through the FIFO, long ones by DMA (12.6), the
 * caller asleep until the DMA's interrupt. Each block has two DMA channels of its own; chip select is a GPIO. */
#include "duneos/hal_spi.h"

#include <errno.h>
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>

#include "duneos/hal_gpio.h"
#include "duneos/hal_time.h"
#include "duneos/osal.h"
#include "kernel_irq.h"
#include "rp2350_hal.h"

#include "hardware/clocks.h"
#include "hardware/regs/addressmap.h"
#include "hardware/regs/dma.h"
#include "hardware/regs/dreq.h"
#include "hardware/regs/intctrl.h"
#include "hardware/regs/resets.h"
#include "hardware/regs/spi.h"

#define BUSES        2u
#define FUNCSEL_SPI  1u
#define FIFO_DEPTH   8u
#define DMA_FROM     48u     /* bytes: below, waking a task costs more than the transfer */
#define DMA_SLACK_MS 50u

struct duneos_hal_spi {
    uintptr_t             base;      /* 0 while the bus is not started */
    unsigned              tx_channel;
    osal_mutex_t          lock;
    osal_sem_t            done;
    duneos_hal_spi_dev_t *set_for;   /* the device whose mode and speed are in the registers */
    unsigned              set_bits;
    unsigned              users;
    int                   pins[3];   /* clock, out, in */
};

struct duneos_hal_spi_dev {
    duneos_hal_spi_t *bus;
    int               cs_pin;
    uint8_t           mode;
    uint8_t           prescale;      /* even, 2..254 */
    uint8_t           divide;        /* 0..255, plus one */
    uint32_t          hz;            /* what the dividers give */
};

static struct duneos_hal_spi s_bus[BUSES];

#define REG(b, r)     RP2350_REG((b)->base + SPI_SSP##r##_OFFSET)
#define CHANNEL(n, r) RP2350_REG(DMA_BASE + (n) * DMA_CH1_READ_ADDR_OFFSET + DMA_CH0_##r##_OFFSET)
#define DMA(r)        RP2350_REG(DMA_BASE + DMA_##r##_OFFSET)

static void dma_irq(void)
{
    uint32_t raised = DMA(INTS0);
    DMA(INTS0) = raised;
    for (unsigned i = 0; i < BUSES; i++)
        if (s_bus[i].base && raised & (3u << s_bus[i].tx_channel)) osal_sem_give_from_isr(s_bus[i].done, NULL);
}

/* The fastest clock not above `hz`. */
static void clock_choose(duneos_hal_spi_dev_t *d, uint32_t hz)
{
    uint32_t in = clock_get_hz(clk_peri), best = 0;
    d->prescale = 254;
    d->divide = 255;
    for (uint32_t pre = 2; pre <= 254u; pre += 2) {
        uint32_t step = in / pre, div = (step + hz - 1u) / hz;
        if (div == 0) div = 1;
        if (div > 256u || step / div <= best) continue;
        best = step / div;
        d->prescale = (uint8_t)pre;
        d->divide = (uint8_t)(div - 1u);
    }
    d->hz = in / d->prescale / (d->divide + 1u);
}

static void apply(duneos_hal_spi_t *b, duneos_hal_spi_dev_t *d, unsigned bits)
{
    if (b->set_for == d && b->set_bits == bits) return;
    REG(b, CR1) = 0;
    REG(b, CPSR) = d->prescale;
    REG(b, CR0) = (bits - 1u) | (uint32_t)d->divide << SPI_SSPCR0_SCR_LSB
                  | (d->mode & 2u ? SPI_SSPCR0_SPO_BITS : 0u) | (d->mode & 1u ? SPI_SSPCR0_SPH_BITS : 0u);
    REG(b, CR1) = SPI_SSPCR1_SSE_BITS;
    b->set_for = d;
    b->set_bits = bits;
}

static void by_fifo(duneos_hal_spi_t *b, const uint8_t *tx, uint8_t *rx, size_t len)
{
    size_t sent = 0, got = 0;
    while (got < len) {
        if (sent < len && sent - got < FIFO_DEPTH && REG(b, SR) & SPI_SSPSR_TNF_BITS) {
            REG(b, DR) = tx ? tx[sent] : 0u;
            sent++;
        }
        if (REG(b, SR) & SPI_SSPSR_RNE_BITS) {
            uint8_t c = (uint8_t)REG(b, DR);
            if (rx) rx[got] = c;
            got++;
        }
    }
}

static uint32_t channel_ctrl(unsigned channel, unsigned request, uint32_t how)
{
    return DMA_CH0_CTRL_TRIG_EN_BITS | how | channel << DMA_CH0_CTRL_TRIG_CHAIN_TO_LSB
           | request << DMA_CH0_CTRL_TRIG_TREQ_SEL_LSB;
}

/* `len` counts the words of `bits`, 8 or 16. */
static int by_dma(duneos_hal_spi_t *b, const void *tx, void *rx, size_t len, unsigned bits, uint32_t hz)
{
    static const uint16_t zero;
    uint32_t size = bits == 16u ? 1u << DMA_CH0_CTRL_TRIG_DATA_SIZE_LSB : 0u;
    unsigned send = b->tx_channel, take = send + 1u;
    unsigned request = b == &s_bus[1] ? DREQ_SPI1_TX : DREQ_SPI0_TX;
    uintptr_t fifo = b->base + SPI_SSPDR_OFFSET;
    uint16_t dump;

    /* Everything received is taken, wanted or not: its last byte is the end of the transfer. */
    CHANNEL(take, READ_ADDR) = fifo;
    CHANNEL(take, WRITE_ADDR) = (uintptr_t)(rx ? rx : &dump);
    CHANNEL(take, TRANS_COUNT) = (uint32_t)len;
    CHANNEL(send, READ_ADDR) = (uintptr_t)(tx ? tx : &zero);
    CHANNEL(send, WRITE_ADDR) = fifo;
    CHANNEL(send, TRANS_COUNT) = (uint32_t)len;
    REG(b, DMACR) = SPI_SSPDMACR_TXDMAE_BITS | SPI_SSPDMACR_RXDMAE_BITS;
    CHANNEL(take, CTRL_TRIG) = channel_ctrl(take, request + 1u, size | (rx ? DMA_CH0_CTRL_TRIG_INCR_WRITE_BITS : 0u));
    CHANNEL(send, CTRL_TRIG) = channel_ctrl(send, request, size | (tx ? DMA_CH0_CTRL_TRIG_INCR_READ_BITS : 0u));

    int rc = osal_sem_take(b->done, (uint32_t)((uint64_t)len * bits * 1000u / hz) + DMA_SLACK_MS);
    if (rc != 0) {
        CHANNEL(send, CTRL_TRIG) = 0;
        CHANNEL(take, CTRL_TRIG) = 0;
        DMA(CHAN_ABORT) = 3u << send;
        while (DMA(CHAN_ABORT) & 3u << send) {
        }
        while (REG(b, SR) & SPI_SSPSR_RNE_BITS) (void)REG(b, DR);
        (void)osal_sem_take(b->done, 0);
    }
    REG(b, DMACR) = 0;
    return rc;
}

int duneos_hal_spi_transfer(duneos_hal_spi_dev_t *dev, const void *tx_buf, void *rx_buf, size_t len)
{
    if (!dev || (!tx_buf && !rx_buf)) {
        errno = EINVAL;
        return -1;
    }
    duneos_hal_spi_t *b = dev->bus;
    /* A flash write makes the flash unreadable, which stops a core for a moment but fails a DMA. */
    bool in_flash = tx_buf && (uintptr_t)tx_buf < SRAM_BASE;
    int rc = 0;
    osal_mutex_lock(b->lock);
    apply(b, dev, 8);
    if (dev->cs_pin >= 0) (void)duneos_hal_gpio_set_level(dev->cs_pin, 0);
    if (len < DMA_FROM || in_flash) by_fifo(b, tx_buf, rx_buf, len);
    else rc = by_dma(b, tx_buf, rx_buf, len, 8, dev->hz);
    if (dev->cs_pin >= 0) (void)duneos_hal_gpio_set_level(dev->cs_pin, 1);
    osal_mutex_unlock(b->lock);
    if (rc == 0) return 0;
    errno = EIO;
    return -1;
}

int duneos_hal_spi_write_words(duneos_hal_spi_dev_t *dev, const uint16_t *words, size_t count)
{
    if (!dev || !words || (uintptr_t)words % 2u || (uintptr_t)words < SRAM_BASE) {
        errno = EINVAL;
        return -1;
    }
    duneos_hal_spi_t *b = dev->bus;
    osal_mutex_lock(b->lock);
    apply(b, dev, 16);
    if (dev->cs_pin >= 0) (void)duneos_hal_gpio_set_level(dev->cs_pin, 0);
    int rc = by_dma(b, words, NULL, count, 16, dev->hz);
    if (dev->cs_pin >= 0) (void)duneos_hal_gpio_set_level(dev->cs_pin, 1);
    osal_mutex_unlock(b->lock);
    if (rc == 0) return 0;
    errno = EIO;
    return -1;
}

duneos_hal_spi_t *duneos_hal_spi_bus_init(const duneos_hal_spi_bus_config_t *cfg)
{
    if (!cfg || cfg->bus_id < 0 || cfg->bus_id >= (int)BUSES) {
        errno = EINVAL;
        return NULL;
    }
    struct duneos_hal_spi *b = &s_bus[cfg->bus_id];
    const int pins[] = { cfg->clk_pin, cfg->mosi_pin, cfg->miso_pin };
    if (b->base) {
        if (pins[0] != b->pins[0] || pins[1] != b->pins[1] || (pins[2] >= 0 && pins[2] != b->pins[2])) {
            errno = EINVAL;
            return NULL;
        }
        b->users++;
        return b;
    }
    if (!b->lock) b->lock = osal_mutex_create();
    if (!b->done) b->done = osal_sem_create_binary();
    if (!b->lock || !b->done) {
        errno = ENOMEM;
        return NULL;
    }
    rp2350_unreset((cfg->bus_id ? RESETS_RESET_SPI1_BITS : RESETS_RESET_SPI0_BITS) | RESETS_RESET_DMA_BITS);
    b->tx_channel = 2u * (unsigned)cfg->bus_id;
    b->set_for = NULL;
    for (unsigned i = 0; i < sizeof(pins) / sizeof(pins[0]); i++)
        if (pins[i] >= 0 && rp2350_gpio_function((unsigned)pins[i], FUNCSEL_SPI) != 0) {
            errno = EINVAL;
            return NULL;
        }
    memcpy(b->pins, pins, sizeof(pins));
    b->users = 1;
    b->base = cfg->bus_id ? SPI1_BASE : SPI0_BASE;
    DMA(INTE0) |= 2u << b->tx_channel;      /* the receiving channel ends last */
    kernel_irq_attach(DMA_IRQ_0, dma_irq);
    return b;
}

void duneos_hal_spi_bus_deinit(duneos_hal_spi_t *bus)
{
    if (!bus || !bus->base || --bus->users) return;
    REG(bus, CR1) = 0;
    DMA(INTE0) &= ~(2u << bus->tx_channel);
    bus->base = 0;
}

duneos_hal_spi_dev_t *duneos_hal_spi_dev_add(duneos_hal_spi_t *bus, const duneos_hal_spi_dev_config_t *cfg)
{
    duneos_hal_spi_dev_t *d = bus && cfg ? calloc(1, sizeof(*d)) : NULL;
    if (!d) {
        errno = bus && cfg ? ENOMEM : EINVAL;
        return NULL;
    }
    d->bus = bus;
    d->cs_pin = -1;
    if (duneos_hal_spi_dev_reconfig(d, cfg) != 0) {
        free(d);
        return NULL;
    }
    return d;
}

int duneos_hal_spi_dev_reconfig(duneos_hal_spi_dev_t *dev, const duneos_hal_spi_dev_config_t *cfg)
{
    if (!dev || !cfg || cfg->mode > 3u || !cfg->freq_hz) {
        errno = EINVAL;
        return -1;
    }
    osal_mutex_lock(dev->bus->lock);
    if (cfg->cs_pin >= 0 && cfg->cs_pin != dev->cs_pin) {
        (void)duneos_hal_gpio_set_level(cfg->cs_pin, 1);
        if (duneos_hal_gpio_set_dir(cfg->cs_pin, DUNEOS_GPIO_DIR_OUTPUT) != 0) {
            osal_mutex_unlock(dev->bus->lock);
            return -1;
        }
    }
    dev->cs_pin = cfg->cs_pin;
    dev->mode = cfg->mode;
    clock_choose(dev, cfg->freq_hz);
    dev->bus->set_for = NULL;
    osal_mutex_unlock(dev->bus->lock);
    return 0;
}

/* The chip-select line stays an output, high: a panel must not see it float. */
void duneos_hal_spi_dev_remove(duneos_hal_spi_dev_t *dev)
{
    if (!dev) return;
    osal_mutex_lock(dev->bus->lock);
    if (dev->bus->set_for == dev) dev->bus->set_for = NULL;
    osal_mutex_unlock(dev->bus->lock);
    free(dev);
}
