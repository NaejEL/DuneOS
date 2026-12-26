/* The two I2C blocks (datasheet 12.2), interrupt-driven. The pins decide the block, as the chip wires them: GPIO 0, 1,
 * 4, 5, 8, 9... belong to I2C0 and 2, 3, 6, 7... to I2C1, so a board's bus number is DuneOS's own. */
#include "duneos/hal_i2c.h"

#include <errno.h>
#include <stdbool.h>

#include "duneos/hal_gpio.h"
#include "duneos/hal_time.h"
#include "duneos/klog.h"
#include "duneos/osal.h"
#include "kernel_irq.h"
#include "rp2350_hal.h"

#include "hardware/clocks.h"
#include "hardware/regs/addressmap.h"
#include "hardware/regs/i2c.h"
#include "hardware/regs/intctrl.h"
#include "hardware/regs/resets.h"

#define BLOCKS      2u
#define FUNCSEL_I2C 3u
#define FIFO        16u
#define SLACK_MS    20u
#define FREE_CLOCKS 9u      /* enough for a device cut in the middle of a byte to let SDA go */

struct duneos_hal_i2c {
    uintptr_t      base;            /* 0 while the block is not started */
    uint32_t       freq_hz;
    int            sda_pin, scl_pin;
    osal_mutex_t   lock;
    osal_sem_t     done;
    const uint8_t *tx;              /* the transfer in progress; its bytes are counted by the interrupt */
    uint8_t       *rx;
    uint32_t       tx_len, rx_len, asked, got;
    volatile bool  refused;
};

static struct duneos_hal_i2c s_i2c[BLOCKS];
static const char *TAG = "duneos/i2c";

#define REG(h, r)  RP2350_REG((h)->base + I2C_IC_##r##_OFFSET)
#define END_BITS   (I2C_IC_INTR_MASK_M_STOP_DET_BITS | I2C_IC_INTR_MASK_M_TX_ABRT_BITS)

/* One command per byte, writes first. No more reads are asked than the receive FIFO can hold. */
static void pump(struct duneos_hal_i2c *h)
{
    while (REG(h, RXFLR)) {
        uint8_t c = (uint8_t)REG(h, DATA_CMD);
        if (h->got < h->rx_len) h->rx[h->got++] = c;
    }
    uint32_t total = h->tx_len + h->rx_len;
    while (h->asked < total && REG(h, TXFLR) < FIFO) {
        bool reading = h->asked >= h->tx_len;
        if (reading && h->asked - h->tx_len - h->got >= FIFO) break;
        uint32_t cmd = reading ? I2C_IC_DATA_CMD_CMD_BITS : h->tx[h->asked];
        if (reading && h->tx_len && h->asked == h->tx_len) cmd |= I2C_IC_DATA_CMD_RESTART_BITS;
        if (h->asked + 1u == total) cmd |= I2C_IC_DATA_CMD_STOP_BITS;
        REG(h, DATA_CMD) = cmd;
        h->asked++;
    }
    bool room = h->asked < total && !(h->asked >= h->tx_len && h->asked - h->tx_len - h->got >= FIFO);
    REG(h, INTR_MASK) = END_BITS | (h->rx_len ? I2C_IC_INTR_MASK_M_RX_FULL_BITS : 0u)
                        | (room ? I2C_IC_INTR_MASK_M_TX_EMPTY_BITS : 0u);
}

static void irq(struct duneos_hal_i2c *h)
{
    uint32_t why = REG(h, INTR_STAT);
    if (why & I2C_IC_INTR_STAT_R_TX_ABRT_BITS) {    /* no answer: the block still sends the stop */
        h->refused = true;
        (void)REG(h, CLR_TX_ABRT);
        REG(h, INTR_MASK) = I2C_IC_INTR_MASK_M_STOP_DET_BITS;
    } else {
        pump(h);
    }
    if (!(why & I2C_IC_INTR_STAT_R_STOP_DET_BITS)) return;
    REG(h, INTR_MASK) = 0;
    (void)REG(h, CLR_STOP_DET);
    osal_sem_give_from_isr(h->done, NULL);
}

static void irq0(void) { irq(&s_i2c[0]); }
static void irq1(void) { irq(&s_i2c[1]); }

static void block_start(struct duneos_hal_i2c *h)
{
    bool first = h == &s_i2c[0];
    uint32_t bit = first ? RESETS_RESET_I2C0_BITS : RESETS_RESET_I2C1_BITS;
    RP2350_REG(RESETS_BASE + RESETS_RESET_OFFSET + 0x2000u) = bit;
    rp2350_unreset(bit);
    REG(h, ENABLE) = 0;
    REG(h, CON) = I2C_IC_CON_MASTER_MODE_BITS | I2C_IC_CON_IC_SLAVE_DISABLE_BITS | I2C_IC_CON_IC_RESTART_EN_BITS
                  | I2C_IC_CON_SPEED_VALUE_FAST << I2C_IC_CON_SPEED_LSB;
    uint32_t in = clock_get_hz(clk_sys), period = (in + h->freq_hz / 2u) / h->freq_hz, low = period * 3u / 5u;
    REG(h, FS_SCL_HCNT) = period - low;
    REG(h, FS_SCL_LCNT) = low;
    REG(h, FS_SPKLEN) = low < 16u ? 1u : low / 16u;
    REG(h, SDA_HOLD) = in / 10000000u * 3u + 1u;       /* 300 ns, which the bus standard asks for */
    REG(h, RX_TL) = 0;
    REG(h, TX_TL) = FIFO / 4u;
    REG(h, INTR_MASK) = 0;
    (void)duneos_hal_gpio_set_pull(h->sda_pin, DUNEOS_GPIO_PULL_UP);
    (void)duneos_hal_gpio_set_pull(h->scl_pin, DUNEOS_GPIO_PULL_UP);
    (void)rp2350_gpio_function((unsigned)h->sda_pin, FUNCSEL_I2C);
    (void)rp2350_gpio_function((unsigned)h->scl_pin, FUNCSEL_I2C);
}

/* A device that was cut in the middle of a byte holds SDA low until it has seen the rest of the clocks. */
static void bus_free(struct duneos_hal_i2c *h)
{
    (void)duneos_hal_gpio_set_dir(h->sda_pin, DUNEOS_GPIO_DIR_INPUT);
    (void)duneos_hal_gpio_set_pull(h->sda_pin, DUNEOS_GPIO_PULL_UP);
    (void)duneos_hal_gpio_set_level(h->scl_pin, 0);
    (void)duneos_hal_gpio_set_pull(h->scl_pin, DUNEOS_GPIO_PULL_UP);
    for (unsigned i = 0; i < FREE_CLOCKS && duneos_hal_gpio_get_level(h->sda_pin) == 0; i++) {
        (void)duneos_hal_gpio_set_dir(h->scl_pin, DUNEOS_GPIO_DIR_OUTPUT);
        duneos_hal_delay_us(5);
        (void)duneos_hal_gpio_set_dir(h->scl_pin, DUNEOS_GPIO_DIR_INPUT);
        duneos_hal_delay_us(5);
    }
}

static int transfer(struct duneos_hal_i2c *h, uint16_t addr, const uint8_t *tx, uint16_t tx_len, uint8_t *rx,
                    uint16_t rx_len)
{
    if (!h || !h->base) {
        errno = ENODEV;
        return -1;
    }
    if (addr > 0x7Fu || !(tx_len + rx_len)) {
        errno = EINVAL;
        return -1;
    }
    osal_mutex_lock(h->lock);
    h->tx = tx;
    h->rx = rx;
    h->tx_len = tx_len;
    h->rx_len = rx_len;
    h->asked = h->got = 0;
    h->refused = false;
    REG(h, ENABLE) = 0;
    REG(h, TAR) = addr;
    REG(h, ENABLE) = I2C_IC_ENABLE_ENABLE_BITS;
    REG(h, INTR_MASK) = END_BITS | I2C_IC_INTR_MASK_M_TX_EMPTY_BITS;    /* the interrupt sends everything */

    uint32_t bits = ((uint32_t)tx_len + rx_len + 2u) * 9u;
    int rc = osal_sem_take(h->done, bits * 1000u / h->freq_hz + SLACK_MS);
    if (rc != 0) {
        REG(h, INTR_MASK) = 0;
        (void)osal_sem_take(h->done, 0);
        bus_free(h);
        block_start(h);
    }
    bool ok = rc == 0 && !h->refused && h->got == rx_len;
    osal_mutex_unlock(h->lock);
    if (ok) return 0;
    errno = EIO;
    return -1;
}

int duneos_hal_i2c_write_read(duneos_hal_i2c_t *h, uint16_t addr, const uint8_t *tx_buf, uint16_t tx_len,
                              uint8_t *rx_buf, uint16_t rx_len)
{
    return transfer(h, addr, tx_buf, tx_len, rx_buf, rx_len);
}

/* The block cannot send an address alone: one byte is read and dropped. */
int duneos_hal_i2c_probe(duneos_hal_i2c_t *h, uint16_t addr)
{
    uint8_t byte;
    return transfer(h, addr, NULL, 0, &byte, 1);
}

duneos_hal_i2c_t *duneos_hal_i2c_init(const duneos_hal_i2c_config_t *cfg)
{
    if (!cfg || !cfg->freq_hz || cfg->freq_hz > 1000000u || cfg->sda_pin < 0 || cfg->sda_pin % 2
        || cfg->scl_pin != cfg->sda_pin + 1) {
        errno = EINVAL;
        return NULL;
    }
    unsigned block = (unsigned)cfg->sda_pin / 2u % 2u;
    struct duneos_hal_i2c *h = &s_i2c[block];
    if (h->base) {
        errno = EBUSY;
        return NULL;
    }
    if (!h->lock) h->lock = osal_mutex_create();
    if (!h->done) h->done = osal_sem_create_binary();
    if (!h->lock || !h->done) {
        errno = ENOMEM;
        return NULL;
    }
    h->freq_hz = cfg->freq_hz;
    h->sda_pin = cfg->sda_pin;
    h->scl_pin = cfg->scl_pin;
    bus_free(h);
    h->base = block ? I2C1_BASE : I2C0_BASE;
    block_start(h);
    kernel_irq_attach(block ? I2C1_IRQ : I2C0_IRQ, block ? irq1 : irq0);
    if (duneos_hal_gpio_get_level(cfg->sda_pin) == 0 || duneos_hal_gpio_get_level(cfg->scl_pin) == 0)
        klog_w(TAG, "GPIO %d/%d: a line is held low", cfg->sda_pin, cfg->scl_pin);
    return h;
}

void duneos_hal_i2c_deinit(duneos_hal_i2c_t *h)
{
    if (!h || !h->base) return;
    osal_mutex_lock(h->lock);
    REG(h, INTR_MASK) = 0;
    REG(h, ENABLE) = 0;
    (void)duneos_hal_gpio_release(h->sda_pin, DUNEOS_GPIO_PULL_UP);
    (void)duneos_hal_gpio_release(h->scl_pin, DUNEOS_GPIO_PULL_UP);
    h->base = 0;
    osal_mutex_unlock(h->lock);
}
