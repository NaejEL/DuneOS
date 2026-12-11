/*
 * Infrared receive HAL backend — ESP-IDF RMT receiver (see hal_ir.h).
 *
 * The RMT samples the pin at 1 MHz into level/duration symbols and ends a
 * capture once the line holds one level for the timeout. Partial receive is
 * on, so a frame longer than the symbol buffer arrives in chunks rather than
 * being cut; the callback walks each chunk in the ISR and re-arms the next
 * capture from there, so no task sits between two frames.
 */
#include "duneos/hal_ir.h"

#include "driver/rmt_rx.h"
#include "esp_err.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include <errno.h>
#include <stdatomic.h>

/* 1 tick = 1 µs, so a symbol duration is already in microseconds and the
 * 15-bit idle threshold bounds the timeout at 32767 µs. */
static const uint32_t s_resolution_hz = 1000000;

/* Below the ~3.2 µs the 8-bit filter reaches at the 80 MHz APB clock; every IR
 * mark and space is hundreds of microseconds, so nothing real is filtered. */
static const uint32_t s_glitch_ns = 3000;

static rmt_channel_handle_t          s_chan;
static rmt_symbol_word_t             s_syms[64];
static rmt_receive_config_t          s_rx_cfg;
static const duneos_hal_ir_rx_ops_t *s_ops;
static void                         *s_ctx;
static atomic_bool                   s_rearm;

static int to_errno(esp_err_t err)
{
    switch (err) {
    case ESP_OK:                return 0;
    case ESP_ERR_INVALID_ARG:   return -EINVAL;
    case ESP_ERR_NO_MEM:        return -ENOMEM;
    case ESP_ERR_NOT_FOUND:     return -EBUSY;
    case ESP_ERR_INVALID_STATE: return -EBUSY;
    case ESP_ERR_NOT_SUPPORTED: return -ENODEV;
    default:                    return -EIO;
    }
}

static bool on_recv(rmt_channel_handle_t chan, const rmt_rx_done_event_data_t *ev,
                    void *user)
{
    (void)user;
    for (size_t i = 0; i < ev->num_symbols; i++) {
        const rmt_symbol_word_t *s = &ev->received_symbols[i];
        s_ops->run(s_ctx, s->level0, s->duration0);
        s_ops->run(s_ctx, s->level1, s->duration1);
    }
    if (!ev->flags.is_last) return false;

    bool woken = s_ops->frame_end(s_ctx);
    if (atomic_load(&s_rearm))
        rmt_receive(chan, s_syms, sizeof(s_syms), &s_rx_cfg);
    return woken;
}

int duneos_hal_ir_rx_set_timeout(uint32_t timeout_us)
{
    if (timeout_us == 0 || timeout_us > 32767u) return -EINVAL;
    s_rx_cfg.signal_range_max_ns = timeout_us * 1000u;
    return 0;
}

int duneos_hal_ir_rx_start(int pin, uint32_t timeout_us,
                           const duneos_hal_ir_rx_ops_t *ops, void *ctx)
{
    if (s_chan) return -EBUSY;
    if (!ops || !ops->run || !ops->frame_end || pin < 0) return -EINVAL;
    int rc = duneos_hal_ir_rx_set_timeout(timeout_us);
    if (rc < 0) return rc;

    s_rx_cfg.signal_range_min_ns = s_glitch_ns;
    s_rx_cfg.flags.en_partial_rx = 1;
    s_ops = ops;
    s_ctx = ctx;

    const rmt_rx_channel_config_t cfg = {
        .gpio_num          = (gpio_num_t)pin,
        .clk_src           = RMT_CLK_SRC_DEFAULT,
        .resolution_hz     = s_resolution_hz,
        .mem_block_symbols = 48,
    };
    rmt_channel_handle_t chan = NULL;
    esp_err_t err = rmt_new_rx_channel(&cfg, &chan);
    if (err != ESP_OK) return to_errno(err);

    const rmt_rx_event_callbacks_t cbs = { .on_recv_done = on_recv };
    err = rmt_rx_register_event_callbacks(chan, &cbs, NULL);
    if (err == ESP_OK) err = rmt_enable(chan);
    if (err != ESP_OK) {
        rmt_del_channel(chan);
        return to_errno(err);
    }

    s_chan = chan;
    atomic_store(&s_rearm, true);
    err = rmt_receive(chan, s_syms, sizeof(s_syms), &s_rx_cfg);
    if (err != ESP_OK) {
        (void)duneos_hal_ir_rx_stop();
        return to_errno(err);
    }
    return 0;
}

int duneos_hal_ir_rx_stop(void)
{
    if (!s_chan) return 0;
    atomic_store(&s_rearm, false);
    /* rmt_disable() refuses while the ISR on the other core is between two
     * captures (RMT_FSM_WAIT); that window is a few instructions long. It
     * also refuses a channel an earlier failed stop already disabled, so
     * rmt_del_channel(), which needs a disabled channel, has the last word. */
    for (int tries = 0; tries < 10; tries++) {
        if (rmt_disable(s_chan) != ESP_ERR_INVALID_STATE) break;
        vTaskDelay(1);
    }
    esp_err_t err = rmt_del_channel(s_chan);
    if (err != ESP_OK) return to_errno(err);
    s_chan = NULL;
    return 0;
}
