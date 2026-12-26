/*
 * SPI HAL backend — duneos/hal_spi.h on the SPI low-level layer (hal/spi_ll.h), not on ESP-IDF's
 * spi_master (ADR 085). The transfer engine is ll_spi_xfer.h; this file holds what needs the SDK:
 * the clock gate, the pads, the DMA channels, the interrupt, the lock and the semaphore. It serves
 * the ESP32 and the ESP32-S3.
 *
 * One owner of the bus at a time, under an OSAL mutex waited for with a bound. The chip selects
 * are plain GPIOs driven here: any number of devices, a select that stays low over as many
 * transfers as the owner wants, and none that floats when its device closes. The interrupt handler
 * is a flash function, not an IRAM one (RAM-02): a transfer waits while the cache is off.
 */
#include "duneos/hal_spi.h"
#include "duneos/hal_gpio.h"
#include "duneos/hal_time.h"
#include "duneos/klog.h"
#include "duneos/osal.h"

#include "ll_idf.h"
#include "ll_spi_xfer.h"

#include "esp_err.h"
#include "esp_memory_utils.h"
#include "hal/gpio_ll.h"
#include "soc/soc_caps.h"
#include "soc/spi_periph.h"

#if CONFIG_IDF_TARGET_ESP32
#include "soc/dport_reg.h"
#endif

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>

static const char *TAG = "duneos/hal_spi";

/* A bus is held for one SD command at most, which gives up before this (sd_spi.h). */
#define HAL_SPI_LOCK_MS  5000u

/* The input path through the GPIO matrix on the ESP32 (spi_hal_cal_timing), and the margin
 * ESP-IDF adds to it. */
#define ESP32_MATRIX_DELAY_NS  26u

#ifdef IO_BENCH
unsigned       ll_spi_dbg;
unsigned       ll_spi_trace_n = LL_SPI_TRACE_LEN;
ll_spi_trace_t ll_spi_trace[LL_SPI_TRACE_LEN];
uint32_t       ll_spi_trace_regs[LL_SPI_TRACE_REGS];
uint8_t       *ll_spi_trace_ff;

int duneos_hal_spi_bench_line(unsigned i, char *out, size_t cap)
{
    if (i == 0) {
        const uint32_t *r = ll_spi_trace_regs;
        return snprintf(out, cap, "regs %lx %lx %lx %lx %lx %lx %lx %lx %lx %lx %lx %lx %lx %lx %lx %lx %lx",
                        (unsigned long)r[0], (unsigned long)r[1], (unsigned long)r[2], (unsigned long)r[3],
                        (unsigned long)r[4], (unsigned long)r[5], (unsigned long)r[6], (unsigned long)r[7],
                        (unsigned long)r[8], (unsigned long)r[9], (unsigned long)r[10], (unsigned long)r[11],
                        (unsigned long)r[12], (unsigned long)r[13], (unsigned long)r[14], (unsigned long)r[15],
                        (unsigned long)r[16]);
    }
    if (i > LL_SPI_TRACE_LEN || i > ll_spi_trace_n) return 0;
    const ll_spi_trace_t *t = &ll_spi_trace[i - 1];
    return snprintf(out, cap, "%u B %s%s %lu us cmd %lx slave %lx w0 %lx raw %lx st %lx rxd %lx eof %d", t->n,
                    t->dma ? "dma" : "buf", t->sleep ? " irq" : "", (unsigned long)t->us, (unsigned long)t->cmd,
                    (unsigned long)t->slave, (unsigned long)t->w0, (unsigned long)t->raw,
                    (unsigned long)t->status, (unsigned long)t->desc, t->eof_at == t->desc_at);
}
#endif

struct duneos_hal_spi {
    ll_spi_t              x;           /* first: its descriptors are read by the DMA */
    osal_mutex_t          lock;
    osal_sem_t            done;
    intr_handle_t         intr;
    duneos_hal_spi_dev_t *holder;      /* the device whose owner took the bus for several transfers */
    uint8_t              *bounce;
    void                 *gdma_tx;
    void                 *gdma_rx;
    uint32_t              src_hz;
    int8_t                host;
    int8_t                mosi, miso, clk;
    uint8_t               users;
    bool                  iomux;
};

struct duneos_hal_spi_dev {
    duneos_hal_spi_t *bus;
    ll_spi_dev_t      d;
    int8_t            cs;
};

static duneos_hal_spi_t *s_bus[SOC_SPI_PERIPH_NUM];

static int env_wait(void *ctx, uint32_t ms)
{
    duneos_hal_spi_t *h = ctx;
    return osal_sem_take(h->done, ms) == 0;
}

static void env_periph_reset(void *ctx)
{
    duneos_hal_spi_t *h = ctx;
    LL_PERIPH_ATOMIC() {
        spi_ll_reset_register(h->host);
        spi_ll_enable_clock(h->host, true);
        spi_ll_set_clk_source(h->x.hw, SPI_CLK_SRC_DEFAULT);
    }
}

static bool env_dma_reaches(const void *p, size_t n)
{
    return esp_ptr_dma_capable(p) && esp_ptr_dma_capable((const uint8_t *)p + n - 1);
}

static uint8_t *env_bounce(void *ctx)
{
    duneos_hal_spi_t *h = ctx;
    if (!h->bounce)
        h->bounce = osal_mem_aligned_alloc(4, LL_SPI_BOUNCE, OSAL_MEM_DMA);
    return h->bounce;
}

static const ll_spi_env_t s_env = {
    .wait         = env_wait,
    .now_us       = duneos_hal_monotonic_us,
    .periph_reset = env_periph_reset,
    .dma_reaches  = env_dma_reaches,
    .bounce       = env_bounce,
};

static void spi_isr(void *arg)
{
    duneos_hal_spi_t *h = arg;
    if (!ll_spi_isr(&h->x))
        return;
    bool woken = false;
    osal_sem_give_from_isr(h->done, &woken);
    osal_yield_from_isr(woken);
}

/* ---- DMA ----------------------------------------------------------------- */

#if SOC_GDMA_SUPPORTED
static int dma_claim(duneos_hal_spi_t *h)
{
    h->x.dma_tx = (int8_t)ll_gdma_claim(true, &h->gdma_tx);
    h->x.dma_rx = (int8_t)ll_gdma_claim(false, &h->gdma_rx);
    if (h->x.dma_tx < 0 || h->x.dma_rx < 0)
        return -EBUSY;
    int periph = h->host == SPI2_HOST ? SOC_GDMA_TRIG_PERIPH_SPI2 : SOC_GDMA_TRIG_PERIPH_SPI3;
    gdma_dev_t *g = GDMA_LL_GET_HW(0);
    uint32_t tx = (uint32_t)h->x.dma_tx, rx = (uint32_t)h->x.dma_rx;
    gdma_ll_tx_reset_channel(g, tx);
    gdma_ll_tx_connect_to_periph(g, tx, periph);
    gdma_ll_tx_enable_data_burst(g, tx, true);
    gdma_ll_tx_enable_descriptor_burst(g, tx, true);
    gdma_ll_rx_reset_channel(g, rx);
    gdma_ll_rx_connect_to_periph(g, rx, periph);
    gdma_ll_rx_enable_data_burst(g, rx, true);
    gdma_ll_rx_enable_descriptor_burst(g, rx, true);
    return 0;
}

static void dma_free(duneos_hal_spi_t *h)
{
    gdma_dev_t *g = GDMA_LL_GET_HW(0);
    if (h->gdma_tx) {
        gdma_ll_tx_stop(g, (uint32_t)h->x.dma_tx);
        gdma_ll_tx_disconnect_all(g, (uint32_t)h->x.dma_tx);
        ll_gdma_free(h->gdma_tx);
    }
    if (h->gdma_rx) {
        gdma_ll_rx_stop(g, (uint32_t)h->x.dma_rx);
        gdma_ll_rx_disconnect_all(g, (uint32_t)h->x.dma_rx);
        ll_gdma_free(h->gdma_rx);
    }
    h->gdma_tx = h->gdma_rx = NULL;
}
#else
/* The ESP32's two SPI DMA channels share one clock gate and one reset. Nothing else in the image
 * takes them: SPI2 always has the first, SPI3 the second. */
static uint8_t s_dma_users;

static int dma_claim(duneos_hal_spi_t *h)
{
    LL_PERIPH_ATOMIC() {
        if (s_dma_users++ == 0) {
            spi_dma_ll_enable_bus_clock(h->host, true);
            spi_dma_ll_reset_register(h->host);
        }
        uint32_t sel = DPORT_REG_READ(DPORT_SPI_DMA_CHAN_SEL_REG);
        sel &= ~(3u << (h->host * 2));
        DPORT_REG_WRITE(DPORT_SPI_DMA_CHAN_SEL_REG, sel | ((uint32_t)h->host << (h->host * 2)));
    }
    return 0;
}

static void dma_free(duneos_hal_spi_t *h)
{
    LL_PERIPH_ATOMIC() {
        if (--s_dma_users == 0)
            spi_dma_ll_enable_bus_clock(h->host, false);
    }
}
#endif

/* ---- pads ---------------------------------------------------------------- */

static bool pads_on_iomux(const duneos_hal_spi_t *h)
{
    const spi_signal_conn_t *sig = &spi_periph_signal[h->host];
    return h->clk == sig->spiclk_iomux_pin && (h->mosi < 0 || h->mosi == sig->spid_iomux_pin) &&
           (h->miso < 0 || h->miso == sig->spiq_iomux_pin);
}

static void miso_route(const duneos_hal_spi_t *h)
{
    const spi_signal_conn_t *sig = &spi_periph_signal[h->host];
    if (h->miso < 0)
        return;
    duneos_hal_gpio_release(h->miso, DUNEOS_GPIO_PULL_NONE);
    if (h->iomux)
        ll_pad_iomux_in(h->miso, sig->func, sig->spiq_in);
    else
        gpio_matrix_input((gpio_num_t)h->miso, sig->spiq_in, false);
}

static void outputs_route(const duneos_hal_spi_t *h)
{
    const spi_signal_conn_t *sig = &spi_periph_signal[h->host];
    const int pins[2] = { h->clk, h->mosi };
    for (int i = 0; i < 2; i++) {
        if (pins[i] < 0)
            continue;
        duneos_hal_gpio_release(pins[i], DUNEOS_GPIO_PULL_NONE);
        if (h->iomux) {
            ll_gpio_reserve(pins[i]);
            ll_pad_iomux_out(pins[i], sig->func);
        } else {
            ll_gpio_route_out(pins[i], i == 0 ? sig->spiclk_out : sig->spid_out);
        }
    }
}

static void pads_release(const duneos_hal_spi_t *h)
{
    gpio_matrix_input(GPIO_MATRIX_CONST_ONE_INPUT, spi_periph_signal[h->host].spiq_in, false);
    if (h->clk >= 0)  duneos_hal_gpio_release(h->clk, DUNEOS_GPIO_PULL_NONE);
    if (h->mosi >= 0) duneos_hal_gpio_release(h->mosi, DUNEOS_GPIO_PULL_NONE);
    if (h->miso >= 0) duneos_hal_gpio_release(h->miso, DUNEOS_GPIO_PULL_NONE);
}

/* ---- bus ----------------------------------------------------------------- */

static void bus_free(duneos_hal_spi_t *h)
{
    if (h->done) osal_sem_destroy(h->done);
    if (h->lock) osal_mutex_destroy(h->lock);
    osal_mem_free(h->bounce);
    osal_mem_free(h);
}

/* Called at boot and by the card's administration, one at a time (vfs.c). */
duneos_hal_spi_t *duneos_hal_spi_bus_init(const duneos_hal_spi_bus_config_t *cfg)
{
    if (cfg->bus_id <= SPI1_HOST || cfg->bus_id >= SOC_SPI_PERIPH_NUM || cfg->clk_pin < 0) {
        klog_e(TAG, "SPI host %d is not a controller of this chip", cfg->bus_id);
        errno = EINVAL;
        return NULL;
    }
    duneos_hal_spi_t *h = s_bus[cfg->bus_id];
    if (h) {
        if (h->miso < 0 && cfg->miso_pin >= 0) {
            h->miso = (int8_t)cfg->miso_pin;
            h->iomux = h->iomux && pads_on_iomux(h);
            miso_route(h);
        }
        if (cfg->clk_pin != h->clk || cfg->mosi_pin != h->mosi ||
            (cfg->miso_pin >= 0 && cfg->miso_pin != h->miso)) {
            klog_e(TAG, "SPI host %d is up on other pins", cfg->bus_id);
            errno = EBUSY;
            return NULL;
        }
        h->users++;
        return h;
    }

    h = osal_mem_calloc(1, sizeof(*h), OSAL_MEM_DMA);
    if (!h) { errno = ENOMEM; return NULL; }
    h->lock = osal_mutex_create();
    h->done = osal_sem_create_binary();
    int rc = -ENOMEM;
    if (!h->lock || !h->done)
        goto fail;
    h->host = (int8_t)cfg->bus_id;
    h->mosi = (int8_t)cfg->mosi_pin;
    h->miso = (int8_t)cfg->miso_pin;
    h->clk  = (int8_t)cfg->clk_pin;
    h->iomux = pads_on_iomux(h);
    h->users = 1;
    h->x.hw  = SPI_LL_GET_HW(h->host);
    h->x.env = &s_env;
    h->x.ctx = h;

    rc = -EIO;
    if (!ll_clk_src_enable(SPI_CLK_SRC_DEFAULT))
        goto fail;
    h->src_hz = ll_clk_src_hz(SPI_CLK_SRC_DEFAULT, false);
    if (h->src_hz == 0)
        goto fail_clk;
    LL_PERIPH_ATOMIC() {
        spi_ll_enable_bus_clock(h->host, true);
    }
    env_periph_reset(h);
    rc = dma_claim(h);
    if (rc != 0)
        goto fail_dma;
    ll_spi_hw_setup(&h->x);
    esp_err_t err = ll_intr_alloc(spi_periph_signal[h->host].irq, ESP_INTR_FLAG_LEVEL1, spi_isr, h, &h->intr);
    if (err != ESP_OK) {
        rc = -EIO;
        goto fail_dma;
    }
    outputs_route(h);
    miso_route(h);
    s_bus[h->host] = h;
    return h;

fail_dma:
    dma_free(h);
    LL_PERIPH_ATOMIC() {
        spi_ll_enable_bus_clock(h->host, false);
    }
fail_clk:
    ll_clk_src_disable(SPI_CLK_SRC_DEFAULT);
fail:
    klog_e(TAG, "SPI host %d bring-up failed: %d", cfg->bus_id, rc);
    bus_free(h);
    errno = -rc;
    return NULL;
}

void duneos_hal_spi_bus_deinit(duneos_hal_spi_t *h)
{
    if (!h || --h->users != 0)
        return;
    osal_mutex_lock(h->lock);
    s_bus[h->host] = NULL;
    spi_ll_disable_int(h->x.hw);
    (void)ll_intr_free(h->intr);
    pads_release(h);
    dma_free(h);
    LL_PERIPH_ATOMIC() {
        spi_ll_enable_bus_clock(h->host, false);
    }
    ll_clk_src_disable(SPI_CLK_SRC_DEFAULT);
    osal_mutex_unlock(h->lock);
    bus_free(h);
}

/* ---- devices ------------------------------------------------------------- */

static void cs_level(const duneos_hal_spi_dev_t *dev, int level)
{
    if (dev->cs >= 0)
        gpio_ll_set_level(GPIO_LL_GET_HW(0), (uint32_t)dev->cs, (uint32_t)level);
}

static __attribute__((noinline)) int dev_settings(const duneos_hal_spi_t *h, const duneos_hal_spi_dev_config_t *cfg, ll_spi_dev_t *d)
{
    if (cfg->freq_hz == 0 || cfg->mode > 3)
        return -EINVAL;
    d->hz = (uint32_t)spi_ll_master_cal_clock((int)h->src_hz, (int)cfg->freq_hz, 128, &d->clock);
    d->mode = cfg->mode;
    d->miso_delay = 0;
#if CONFIG_IDF_TARGET_ESP32
    /* In source clocks: how late a bit arrives, and how long it lasts. Later than one bit and the
     * controller samples the previous one, which only a bus nobody reads can live with. */
    uint32_t late = h->iomux ? 0 : ESP32_MATRIX_DELAY_NS * (h->src_hz / 1000u) / 1000000u;
    uint32_t bit  = h->src_hz / d->hz;
    if (h->miso >= 0 && late >= bit) {
        klog_e(TAG, "SPI host %d cannot read at %u Hz through the GPIO matrix", h->host, (unsigned)d->hz);
        return -ENOTSUP;
    }
    if (late * 4 <= bit)
        d->miso_delay = cfg->mode == 0 || cfg->mode == 3 ? 2 : 1;
#endif
    return 0;
}

duneos_hal_spi_dev_t *duneos_hal_spi_dev_add(duneos_hal_spi_t *bus,
                                              const duneos_hal_spi_dev_config_t *cfg)
{
    duneos_hal_spi_dev_t *dev = calloc(1, sizeof(*dev));
    if (!dev) { errno = ENOMEM; return NULL; }
    dev->bus = bus;
    dev->cs  = (int8_t)cfg->cs_pin;
    int rc = dev_settings(bus, cfg, &dev->d);
    if (rc != 0) {
        free(dev);
        errno = -rc;
        return NULL;
    }
    if (dev->cs >= 0) {
        duneos_hal_gpio_set_level(dev->cs, 1);
        duneos_hal_gpio_set_dir(dev->cs, DUNEOS_GPIO_DIR_OUTPUT);
        duneos_hal_gpio_revoke(dev->cs);
    }
    return dev;
}

int duneos_hal_spi_dev_reconfig(duneos_hal_spi_dev_t *dev, const duneos_hal_spi_dev_config_t *cfg)
{
    ll_spi_dev_t d;
    int rc = dev_settings(dev->bus, cfg, &d);
    if (rc != 0) { errno = -rc; return -1; }
    bool held = dev->bus->holder == dev;
    if (!held && osal_mutex_lock_timeout(dev->bus->lock, HAL_SPI_LOCK_MS) != 0) {
        errno = ETIMEDOUT;
        return -1;
    }
    dev->d = d;
    if (dev->bus->x.cur == &dev->d)
        dev->bus->x.cur = NULL;
    if (held)
        ll_spi_use(&dev->bus->x, &dev->d);
    else
        osal_mutex_unlock(dev->bus->lock);
    return 0;
}

uint32_t duneos_hal_spi_dev_hz(const duneos_hal_spi_dev_t *dev)
{
    return dev->d.hz;
}

/* The chip select stays an output at its high level: a deselected chip on a shared bus must not
 * wake up on a floating line. */
void duneos_hal_spi_dev_remove(duneos_hal_spi_dev_t *dev)
{
    if (!dev) return;
    osal_mutex_lock(dev->bus->lock);
    if (dev->bus->x.cur == &dev->d)
        dev->bus->x.cur = NULL;
    osal_mutex_unlock(dev->bus->lock);
    free(dev);
}

int duneos_hal_spi_acquire(duneos_hal_spi_dev_t *dev, uint32_t timeout_ms)
{
    if (osal_mutex_lock_timeout(dev->bus->lock, timeout_ms) != 0) {
        errno = ETIMEDOUT;
        return -1;
    }
    dev->bus->holder = dev;
    ll_spi_use(&dev->bus->x, &dev->d);
    return 0;
}

void duneos_hal_spi_select(duneos_hal_spi_dev_t *dev, bool on)
{
    cs_level(dev, on ? 0 : 1);
}

void duneos_hal_spi_release(duneos_hal_spi_dev_t *dev)
{
    cs_level(dev, 1);
    dev->bus->holder = NULL;
    osal_mutex_unlock(dev->bus->lock);
}

int duneos_hal_spi_transfer(duneos_hal_spi_dev_t *dev, const void *tx_buf, void *rx_buf, size_t len)
{
    duneos_hal_spi_t *h = dev->bus;
    if (len == 0) return 0;
    if (!tx_buf && !rx_buf) { errno = EINVAL; return -1; }

    bool held = h->holder == dev;
    if (!held) {
        if (osal_mutex_lock_timeout(h->lock, HAL_SPI_LOCK_MS) != 0) {
            errno = ETIMEDOUT;
            return -1;
        }
        ll_spi_use(&h->x, &dev->d);
        cs_level(dev, 0);
    } else if (!h->x.cur) {
        ll_spi_use(&h->x, &dev->d);     /* a transfer that timed out reset the controller */
    }
    int rc = ll_spi_xfer(&h->x, tx_buf, rx_buf, len);
    if (!held) {
        cs_level(dev, 1);
        osal_mutex_unlock(h->lock);
    }
    if (rc != 0) {
        klog_w(TAG, "SPI host %d: %u bytes did not finish, controller reset", h->host, (unsigned)len);
        errno = -rc;
        return -1;
    }
    return 0;
}
