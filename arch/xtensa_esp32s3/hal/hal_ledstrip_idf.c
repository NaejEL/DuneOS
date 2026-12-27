/* The strip HAL on ESP-IDF's RMT driver: the comparison backend of hal_ledstrip.c, never in a shipped
 * image (arch.cmake). */
#include "duneos/hal_ledstrip.h"
#include "duneos/hal_time.h"
#include "duneos/ledstrip_core.h"

#include "driver/rmt_encoder.h"
#include "driver/rmt_tx.h"
#include "esp_err.h"
#include "soc/soc_caps.h"

#include <errno.h>

typedef struct {
    rmt_channel_handle_t chan;
    rmt_encoder_handle_t enc;
    ledstrip_timing_t    t;
} strip_hw_t;

static strip_hw_t s_hw[DUNEOS_HAL_LEDSTRIP_MAX];

static int to_errno(esp_err_t err)
{
    switch (err) {
    case ESP_OK:                return 0;
    case ESP_ERR_NO_MEM:        return -ENOMEM;
    case ESP_ERR_NOT_FOUND:     return -EBUSY;
    case ESP_ERR_INVALID_ARG:   return -EINVAL;
    case ESP_ERR_TIMEOUT:       return -ETIMEDOUT;
    default:                    return -EIO;
    }
}

/* One RMT symbol per bit, most significant bit first, then one symbol that holds
 * the line low for the latch. Symbols are produced as the hardware drains, so no
 * frame-sized symbol array exists. */
static size_t strip_encode(const void *data, size_t data_size, size_t written,
                           size_t free_syms, rmt_symbol_word_t *symbols, bool *done,
                           void *arg)
{
    const strip_hw_t *hw = arg;
    const uint8_t *bytes = data;
    size_t bits = data_size * 8u;
    size_t n = 0;

    while (n < free_syms && written + n < bits) {
        size_t i = written + n;
        bool one = (bytes[i >> 3] >> (7u - (i & 7u))) & 1u;
        symbols[n].level0    = 1;
        symbols[n].duration0 = one ? hw->t.t1h : hw->t.t0h;
        symbols[n].level1    = 0;
        symbols[n].duration1 = one ? hw->t.t1l : hw->t.t0l;
        n++;
    }
    if (written + n == bits && n < free_syms) {
        symbols[n].level0    = 0;
        symbols[n].duration0 = hw->t.latch;
        symbols[n].level1    = 0;
        symbols[n].duration1 = 0;
        n++;
        *done = true;
    }
    return n;
}

int duneos_hal_ledstrip_claim(unsigned id, int pin, unsigned chip)
{
    if (id >= DUNEOS_HAL_LEDSTRIP_MAX || pin < 0) return -EINVAL;
    strip_hw_t *hw = &s_hw[id];
    if (hw->chan) return -EBUSY;

    ledstrip_timing_t t;
    int rc = ledstrip_timing((ledstrip_chip_t)chip, LEDSTRIP_RMT_RES_HZ, &t);
    if (rc != 0) return rc;

    const rmt_tx_channel_config_t cfg = {
        .gpio_num          = (gpio_num_t)pin,
        .clk_src           = RMT_CLK_SRC_DEFAULT,
        .resolution_hz     = LEDSTRIP_RMT_RES_HZ,
        .mem_block_symbols = SOC_RMT_MEM_WORDS_PER_CHANNEL,
        .trans_queue_depth = 1,
    };
    rmt_channel_handle_t chan = NULL;
    esp_err_t err = rmt_new_tx_channel(&cfg, &chan);
    if (err != ESP_OK) return to_errno(err);

    hw->t = t;
    const rmt_simple_encoder_config_t ecfg = {
        .callback       = strip_encode,
        .arg            = hw,
        .min_chunk_size = 1,
    };
    rmt_encoder_handle_t enc = NULL;
    err = rmt_new_simple_encoder(&ecfg, &enc);
    if (err == ESP_OK) err = rmt_enable(chan);
    if (err != ESP_OK) {
        if (enc) rmt_del_encoder(enc);
        rmt_del_channel(chan);
        return to_errno(err);
    }

    hw->chan = chan;
    hw->enc  = enc;
    return 0;
}

static uint16_t span_us(uint64_t from, uint64_t to)
{
    uint64_t d = to - from;
    return d > UINT16_MAX ? UINT16_MAX : (uint16_t)d;
}

int duneos_hal_ledstrip_send(unsigned id, const uint8_t *wire, size_t len, uint32_t timeout_ms,
                             duneos_hal_ledstrip_times_t *times)
{
    if (id >= DUNEOS_HAL_LEDSTRIP_MAX || !wire || len == 0) return -EINVAL;
    strip_hw_t *hw = &s_hw[id];
    if (!hw->chan) return -EINVAL;

    const rmt_transmit_config_t tx = { .loop_count = 0, .flags.queue_nonblocking = 1 };
    uint64_t t0 = duneos_hal_monotonic_us();
    esp_err_t err = rmt_transmit(hw->chan, hw->enc, wire, len, &tx);
    uint64_t t1 = duneos_hal_monotonic_us();
    if (err != ESP_OK) return to_errno(err);

    err = rmt_tx_wait_all_done(hw->chan, timeout_ms > INT32_MAX ? INT32_MAX : (int)timeout_ms);
    if (times) {
        times->queue_us = span_us(t0, t1);
        times->wait_us = span_us(t1, duneos_hal_monotonic_us());
    }
    if (err == ESP_ERR_TIMEOUT) {
        /* A frame still in flight would make the next transmit fail or wait; a
         * disable/enable cycle drops it so the strip can be written again. */
        (void)rmt_disable(hw->chan);
        (void)rmt_enable(hw->chan);
    }
    return to_errno(err);
}

int duneos_hal_ledstrip_release(unsigned id)
{
    if (id >= DUNEOS_HAL_LEDSTRIP_MAX) return -EINVAL;
    strip_hw_t *hw = &s_hw[id];
    if (!hw->chan) return 0;

    (void)rmt_disable(hw->chan);
    if (hw->enc) {
        rmt_del_encoder(hw->enc);
        hw->enc = NULL;
    }
    esp_err_t err = rmt_del_channel(hw->chan);
    if (err != ESP_OK) return to_errno(err);
    hw->chan = NULL;
    return 0;
}

/* Tells the probe which backend is linked. */
__attribute__((weak)) const char duneos_hal_periph_idf_marker = 1;
