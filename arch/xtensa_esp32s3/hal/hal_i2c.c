/*
 * I2C HAL backend — duneos/hal_i2c.h on the I2C low-level layer (hal/i2c_ll.h), not on ESP-IDF's
 * esp_driver_i2c (ADR 085). The transfer engine is ll_i2c_xfer.h; this file holds what needs the
 * SDK: the clock gate, the pads, the interrupt, the lock and the semaphore. It serves the ESP32,
 * the ESP32-S3 and, through arch/riscv32, the ESP32-P4.
 *
 * The bus lock is the OSAL mutex: one transfer at a time, and the wait inside a transfer is a
 * bounded semaphore take, never an unbounded driver wait. The interrupt handler is a short flash
 * function, not an IRAM one: heap code is in flash (RAM-02), and a transfer simply waits while the
 * cache is off.
 */
#include "duneos/hal_i2c.h"
#include "duneos/hal_time.h"
#include "duneos/klog.h"
#include "duneos/osal.h"

#include "ll_idf.h"
#include "ll_i2c_xfer.h"

#include "esp_err.h"
#include "hal/gpio_ll.h"
#include "hal/i2c_periph.h"
#include "soc/gpio_sig_map.h"
#include "soc/soc_caps.h"

#if CONFIG_IDF_TARGET_ESP32
#include "hal/rtc_io_ll.h"
#include "hal/rtc_io_periph.h"
#endif

#include <errno.h>
#include <stdlib.h>

static const char *TAG = "duneos/hal_i2c";

#ifdef HAL_I2C_PROBE_BUILD
extern void duneos_hal_i2c_probe_note(int port);
#endif

/* With no bound a transfer on a bus a slave holds low never returns: the task is blocked in a
 * wait that is no safe point, so a stop of the app is forced and nothing reports it. The bound is
 * twice the wire time of the frame (nine clocks a byte, address and stops counted as four bytes)
 * plus 50 ms for a stretching slave. */
#define HAL_I2C_SLACK_MS      50u
#define HAL_I2C_PROBE_MS      50u
#define HAL_I2C_CLEAR_HALF_US   5u
#define HAL_I2C_CLEAR_PULSES  9

static uint32_t xfer_timeout_ms(uint32_t freq_hz, size_t bytes)
{
    uint64_t wire_ms = ((uint64_t)(bytes + 4u) * 9u * 1000u) / (freq_hz ? freq_hz : 100000u);
    return (uint32_t)(2u * wire_ms + HAL_I2C_SLACK_MS);
}

struct duneos_hal_i2c {
    ll_i2c_t       x;
    osal_mutex_t   lock;
    osal_sem_t     done;
    intr_handle_t  intr;
    int8_t         port;
    int8_t         sda;
    int8_t         scl;
};

static void pad_pull_up(gpio_dev_t *g, int gpio)
{
#if CONFIG_IDF_TARGET_ESP32
    /* The pull of an RTC pad lives in the RTC IO block, not in the IO MUX (ESP-IDF's gpio_pullup_en
     * takes the same branch). The LL call is not under the RTC IO spinlock the driver takes: the
     * pad is this bus's and nothing else touches its RTC register meanwhile. */
    int rtc = rtc_io_num_map[gpio];
    if (rtc >= 0) {
        rtcio_ll_pulldown_disable(rtc);
        rtcio_ll_pullup_enable(rtc);
        return;
    }
#endif
    gpio_ll_pulldown_dis(g, gpio);
    gpio_ll_pullup_en(g, gpio);
}

/* Level, open drain and pull are in place before the matrix connects the output, so the pad is
 * never driven push-pull for an instant against a slave that holds the line. */
static void pad_prepare(const duneos_hal_i2c_t *h, bool pull)
{
    gpio_dev_t *g = GPIO_LL_GET_HW(0);
    for (int i = 0; i < 2; i++) {
        int pin = i == 0 ? h->sda : h->scl;
        gpio_ll_set_level(g, pin, 1);
        gpio_ll_input_enable(g, pin);
        gpio_ll_od_enable(g, pin);
        if (pull)
            pad_pull_up(g, pin);
    }
}

static void pad_connect(const duneos_hal_i2c_t *h, bool pull)
{
    const i2c_signal_conn_t *sig = &i2c_periph_signal[h->port];
    pad_prepare(h, pull);
    for (int i = 0; i < 2; i++) {
        bool sda = i == 0;
        int pin = sda ? h->sda : h->scl;
        ll_pad_matrix_out(pin, sda ? sig->sda_out_sig : sig->scl_out_sig);
        gpio_matrix_input((gpio_num_t)pin, sda ? sig->sda_in_sig : sig->scl_in_sig, false);
    }
}

/* The matrix first: with CONFIG_HAL_GPIO_USE_ROM_IMPL the ROM's gpio_matrix_output() switches the
 * output on, so anything done to the pad before it is undone. The last word is the pad as an open
 * drain input with its pull, output off. */
static void pad_release(const duneos_hal_i2c_t *h)
{
    gpio_dev_t *g = GPIO_LL_GET_HW(0);
    const i2c_signal_conn_t *sig = &i2c_periph_signal[h->port];
    for (int i = 0; i < 2; i++) {
        bool sda = i == 0;
        int pin = sda ? h->sda : h->scl;
        ll_pad_matrix_out(pin, SIG_GPIO_OUT_IDX);
        gpio_matrix_input(GPIO_MATRIX_CONST_ZERO_INPUT, sda ? sig->sda_in_sig : sig->scl_in_sig, false);
        gpio_ll_set_level(g, pin, 1);
        gpio_ll_od_enable(g, pin);
        gpio_ll_output_disable(g, pin);
        ll_gpio_release(pin);
    }
}

static int env_wait(void *ctx, uint32_t ms)
{
    duneos_hal_i2c_t *h = ctx;
    return osal_sem_take(h->done, ms) == 0;
}

static void env_periph_reset(void *ctx)
{
    duneos_hal_i2c_t *h = ctx;
    LL_PERIPH_ATOMIC() {
        i2c_ll_reset_register(h->port);
    }
}

static void env_set_source(void *ctx)
{
    duneos_hal_i2c_t *h = ctx;
    LL_PERIPH_ATOMIC() {
        i2c_ll_set_source_clk(h->x.hw, I2C_CLK_SRC_DEFAULT);
        i2c_ll_enable_controller_clock(h->x.hw, true);
    }
}

/* A slave left in the middle of a byte holds SDA low: clock SCL until it lets go (nine times at
 * most), then a STOP. The last byte a slave sends is only guaranteed released at the ACK bit, so
 * the loop follows SDA, as ESP-IDF's driver does. */
static void env_clear_bus(void *ctx)
{
    duneos_hal_i2c_t *h = ctx;
    gpio_dev_t *g = GPIO_LL_GET_HW(0);

    gpio_ll_output_enable(g, h->scl);
    ll_pad_matrix_out(h->scl, SIG_GPIO_OUT_IDX);
    gpio_ll_input_enable(g, h->sda);
    gpio_ll_output_enable(g, h->sda);
    ll_pad_matrix_out(h->sda, SIG_GPIO_OUT_IDX);

    gpio_ll_set_level(g, h->scl, 0);
    gpio_ll_set_level(g, h->sda, 1);
    duneos_hal_delay_us(HAL_I2C_CLEAR_HALF_US);
    for (int i = 0; i < HAL_I2C_CLEAR_PULSES && !gpio_ll_get_level(g, h->sda); i++) {
        gpio_ll_set_level(g, h->scl, 1);
        duneos_hal_delay_us(HAL_I2C_CLEAR_HALF_US);
        gpio_ll_set_level(g, h->scl, 0);
        duneos_hal_delay_us(HAL_I2C_CLEAR_HALF_US);
    }
    gpio_ll_set_level(g, h->sda, 0);
    gpio_ll_set_level(g, h->scl, 1);
    duneos_hal_delay_us(HAL_I2C_CLEAR_HALF_US);
    gpio_ll_set_level(g, h->sda, 1);

    pad_connect(h, false);
}

static const ll_i2c_env_t s_env = {
    .wait         = env_wait,
    .delay_us     = duneos_hal_delay_us,
    .now_us       = duneos_hal_monotonic_us,
    .periph_reset = env_periph_reset,
    .set_source   = env_set_source,
    .clear_bus    = env_clear_bus,
};

static void i2c_isr(void *arg)
{
    duneos_hal_i2c_t *h = arg;
    if (!ll_i2c_isr(&h->x))
        return;
    bool woken = false;
    osal_sem_give_from_isr(h->done, &woken);
    osal_yield_from_isr(woken);
}

duneos_hal_i2c_t *duneos_hal_i2c_init(const duneos_hal_i2c_config_t *cfg)
{
    if (cfg->port < 0 || cfg->port >= SOC_I2C_NUM || cfg->freq_hz == 0) {
        klog_e(TAG, "I2C%d at %luHz is not a controller of this chip", cfg->port,
               (unsigned long)cfg->freq_hz);
        return NULL;
    }
    duneos_hal_i2c_t *h = calloc(1, sizeof(*h));
    if (!h)
        return NULL;
    h->lock = osal_mutex_create();
    h->done = osal_sem_create_binary();
    if (!h->lock || !h->done)
        goto fail;

    h->port = (int8_t)cfg->port;
    h->sda = (int8_t)cfg->sda_pin;
    h->scl = (int8_t)cfg->scl_pin;
    h->x.hw = I2C_LL_GET_HW(cfg->port);
    h->x.env = &s_env;
    h->x.ctx = h;
    h->x.freq_hz = cfg->freq_hz;

    if (!ll_clk_src_enable(I2C_CLK_SRC_DEFAULT)) {
        klog_e(TAG, "I2C%d: the source clock cannot be enabled", cfg->port);
        goto fail;
    }
    h->x.src_hz = ll_clk_src_hz(I2C_CLK_SRC_DEFAULT, false);
    if (h->x.src_hz == 0)
        goto fail_clk;

    LL_PERIPH_ATOMIC() {
        i2c_ll_enable_bus_clock(cfg->port, true);
        i2c_ll_reset_register(cfg->port);
    }
    pad_prepare(h, true);
    ll_gpio_route_out(h->sda, i2c_periph_signal[cfg->port].sda_out_sig);
    ll_gpio_route_out(h->scl, i2c_periph_signal[cfg->port].scl_out_sig);
    pad_connect(h, true);
    ll_i2c_hw_setup(&h->x);

    esp_err_t err = ll_intr_alloc(i2c_periph_signal[cfg->port].irq, ESP_INTR_FLAG_LEVEL1, i2c_isr, h, &h->intr);
    if (err != ESP_OK) {
        klog_e(TAG, "I2C%d interrupt: %s", cfg->port, esp_err_to_name(err));
        pad_release(h);
        LL_PERIPH_ATOMIC() {
            i2c_ll_enable_bus_clock(cfg->port, false);
        }
        goto fail_clk;
    }

    klog_i(TAG, "I2C%d ready SDA=%d SCL=%d freq=%luHz",
           cfg->port, cfg->sda_pin, cfg->scl_pin, (unsigned long)cfg->freq_hz);
    return h;

fail_clk:
    ll_clk_src_disable(I2C_CLK_SRC_DEFAULT);
fail:
    if (h->done)
        osal_sem_destroy(h->done);
    if (h->lock)
        osal_mutex_destroy(h->lock);
    free(h);
    return NULL;
}

void duneos_hal_i2c_deinit(duneos_hal_i2c_t *h)
{
    if (!h)
        return;
#ifdef HAL_I2C_PROBE_BUILD
    duneos_hal_i2c_probe_note(-1);
#endif
    osal_mutex_lock(h->lock);
    i2c_ll_disable_intr_mask(h->x.hw, I2C_LL_INTR_MASK);
    (void)ll_intr_free(h->intr);
    pad_release(h);
    ll_clk_src_disable(I2C_CLK_SRC_DEFAULT);
    LL_PERIPH_ATOMIC() {
        i2c_ll_enable_bus_clock(h->port, false);
    }
    osal_mutex_unlock(h->lock);
    osal_sem_destroy(h->done);
    osal_mutex_destroy(h->lock);
    free(h);
}

#ifdef HAL_I2C_PROBE_BUILD
/* The first failed transfers of a comparison build, with what the controller held at the start, at
 * the failure and after the recovery: the one run that explains a bus that fails every read after a
 * NACK. Never in a shipped image. */
static void failure_note(const ll_i2c_t *x, uint16_t addr, int rc)
{
    static int s_noted;
    if (s_noted >= 12)
        return;
    s_noted++;
    const ll_i2c_trace_t *t = &x->tr;
    klog_w(TAG, "fail #%d addr=0x%02x rc=%d phase=%d got=0x%x", s_noted, addr, rc, t->phase,
           (unsigned)t->got);
    klog_w(TAG, " entry: sr=0x%x busy=%u", (unsigned)t->sr_entry, (unsigned)t->busy_entry);
    klog_w(TAG, " fail: sr=0x%x raw=0x%x busy=%u cmd=%x,%x,%x,%x", (unsigned)t->sr_fail,
           (unsigned)t->raw_fail, (unsigned)t->busy_fail, (unsigned)t->cmd_fail[0],
           (unsigned)t->cmd_fail[1], (unsigned)t->cmd_fail[2], (unsigned)t->cmd_fail[3]);
    klog_w(TAG, " stop: busy_before=%u ok=%u; end: sr=0x%x busy=%u cmd=%x,%x,%x,%x",
           (unsigned)t->stop_busy, (unsigned)t->stop_ok, (unsigned)t->sr_end, (unsigned)t->busy_end,
           (unsigned)t->cmd_end[0], (unsigned)t->cmd_end[1], (unsigned)t->cmd_end[2],
           (unsigned)t->cmd_end[3]);
}
#endif

int duneos_hal_i2c_write_read(duneos_hal_i2c_t *h,
                               uint16_t        addr,
                               const uint8_t  *tx_buf, uint16_t tx_len,
                                     uint8_t  *rx_buf, uint16_t rx_len)
{
    if (!h) { errno = EINVAL; return -1; }
    if (addr > 0x7Fu || (tx_len && !tx_buf) || (rx_len && !rx_buf)) { errno = EIO; return -1; }

    osal_mutex_lock(h->lock);
    int rc = ll_i2c_xfer(&h->x, (uint8_t)addr, tx_buf, tx_len, rx_buf, rx_len,
                         xfer_timeout_ms(h->x.freq_hz, (size_t)tx_len + rx_len));
    osal_mutex_unlock(h->lock);
#ifdef HAL_I2C_PROBE_BUILD
    duneos_hal_i2c_probe_note(h->port);
    if (rc != 0)
        failure_note(&h->x, addr, rc);
#endif

    if (rc == -ETIMEDOUT) { errno = ETIMEDOUT; return -1; }
    if (rc != 0) { errno = EIO; return -1; }
    return 0;
}

int duneos_hal_i2c_probe(duneos_hal_i2c_t *h, uint16_t addr)
{
    if (!h) { errno = EINVAL; return -1; }
    if (addr > 0x7Fu) { errno = ENXIO; return -1; }
    osal_mutex_lock(h->lock);
    int rc = ll_i2c_probe(&h->x, (uint8_t)addr, HAL_I2C_PROBE_MS);
    osal_mutex_unlock(h->lock);
    if (rc != 0) { errno = ENXIO; return -1; }
    return 0;
}
