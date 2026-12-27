/*
 * Infrared HAL on ESP-IDF's RMT driver: the comparison backend of hal_ir.c, never in a shipped image
 * (arch.cmake).
 *
 * The RMT samples the pin at 1 MHz into level/duration symbols and ends a
 * capture once the line holds one level for the timeout. Partial receive is
 * on, so a frame longer than the symbol buffer arrives in chunks rather than
 * being cut; the callback walks each chunk in the ISR and re-arms the next
 * capture from there, so no task sits between two frames.
 *
 * The transmitter runs the mirror image on a separate RMT channel: a copy
 * encoder clocks the LIRC mode2 words out at the same 1 µs tick, with a
 * carrier applied to the pulse (high) runs so the demodulating receiver on the
 * far side sees them (ADR 009 criterion 2 — the µs timing and the carrier
 * only exist in this peripheral).
 */
#include "duneos/hal_ir.h"
#include "duneos/lirc_ioctl.h"
#include "duneos/osal.h"
#include "duneos/rf_tx_pack.h"

#include "driver/rmt_common.h"
#include "driver/rmt_encoder.h"
#include "driver/rmt_rx.h"
#include "driver/rmt_tx.h"
#include "esp_err.h"

#include <errno.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>

/* 1 tick = 1 µs, so a symbol duration is already in microseconds and the
 * 15-bit idle threshold bounds the timeout at 32767 µs. */
static const uint32_t s_resolution_hz = 1000000;

/* One RMT receiver per consumer: the remote's /dev/lirc0 and, on a board with
 * a CC1101, the sub-GHz capture's /dev/lirc1 (ADR 071). The second instance
 * exists only when that driver is built, so a board without it keeps the one
 * receiver's footprint. */
#ifdef CONFIG_DUNEOS_DRV_SUBGHZ_RX
#define RECEIVER_TOTAL 2
#elif defined(CONFIG_DUNEOS_DRV_IR_RX)
#define RECEIVER_TOTAL 1
#else
#define RECEIVER_TOTAL 0
#endif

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

#if RECEIVER_TOTAL > 0
/* Below the ~3.2 µs the 8-bit filter reaches at the 80 MHz APB clock; every IR
 * mark and space is hundreds of microseconds, so nothing real is filtered. */
static const uint32_t s_glitch_ns = 3000;

typedef struct {
    rmt_channel_handle_t          chan;
    rmt_symbol_word_t             syms[64];
    rmt_receive_config_t          cfg;
    const duneos_hal_ir_rx_ops_t *ops;
    void                         *ctx;
    atomic_bool                   rearm;
} rx_inst_t;

static rx_inst_t s_rx[RECEIVER_TOTAL];

static rx_inst_t *rx_inst(duneos_hal_ir_rx_id_t id)
{
    return (unsigned)id < RECEIVER_TOTAL ? &s_rx[id] : NULL;
}

static bool on_recv(rmt_channel_handle_t chan, const rmt_rx_done_event_data_t *ev,
                    void *user)
{
    rx_inst_t *r = user;
    for (size_t i = 0; i < ev->num_symbols; i++) {
        const rmt_symbol_word_t *s = &ev->received_symbols[i];
        r->ops->run(r->ctx, s->level0, s->duration0);
        r->ops->run(r->ctx, s->level1, s->duration1);
    }
    if (!ev->flags.is_last)
        return r->ops->chunk_end ? r->ops->chunk_end(r->ctx) : false;

    bool woken = r->ops->frame_end(r->ctx);
    if (atomic_load(&r->rearm))
        rmt_receive(chan, r->syms, sizeof(r->syms), &r->cfg);
    return woken;
}

static int rx_set_timeout(rx_inst_t *r, uint32_t timeout_us)
{
    if (timeout_us == 0 || timeout_us > 32767u) return -EINVAL;
    r->cfg.signal_range_max_ns = timeout_us * 1000u;
    return 0;
}

int duneos_hal_ir_rx_set_timeout(duneos_hal_ir_rx_id_t id, uint32_t timeout_us)
{
    rx_inst_t *r = rx_inst(id);
    return r ? rx_set_timeout(r, timeout_us) : -EINVAL;
}

int duneos_hal_ir_rx_start(duneos_hal_ir_rx_id_t id, int pin, uint32_t timeout_us,
                           const duneos_hal_ir_rx_ops_t *ops, void *ctx)
{
    rx_inst_t *r = rx_inst(id);
    if (!r) return -EINVAL;
    if (r->chan) return -EBUSY;
    if (!ops || !ops->run || !ops->frame_end || pin < 0) return -EINVAL;
    int rc = rx_set_timeout(r, timeout_us);
    if (rc < 0) return rc;

    r->cfg.signal_range_min_ns = s_glitch_ns;
    r->cfg.flags.en_partial_rx = 1;
    r->ops = ops;
    r->ctx = ctx;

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
    err = rmt_rx_register_event_callbacks(chan, &cbs, r);
    if (err == ESP_OK) err = rmt_enable(chan);
    if (err != ESP_OK) {
        rmt_del_channel(chan);
        return to_errno(err);
    }

    r->chan = chan;
    atomic_store(&r->rearm, true);
    err = rmt_receive(chan, r->syms, sizeof(r->syms), &r->cfg);
    if (err != ESP_OK) {
        (void)duneos_hal_ir_rx_stop(id);
        return to_errno(err);
    }
    return 0;
}

int duneos_hal_ir_rx_stop(duneos_hal_ir_rx_id_t id)
{
    rx_inst_t *r = rx_inst(id);
    if (!r) return -EINVAL;
    if (!r->chan) return 0;
    atomic_store(&r->rearm, false);
    /* rmt_disable() refuses while the ISR on the other core is between two
     * captures (RMT_FSM_WAIT); that window is a few instructions long. It
     * also refuses a channel an earlier failed stop already disabled, so
     * rmt_del_channel(), which needs a disabled channel, has the last word. */
    for (int tries = 0; tries < 10; tries++) {
        if (rmt_disable(r->chan) != ESP_ERR_INVALID_STATE) break;
        osal_delay_ms(1);
    }
    esp_err_t err = rmt_del_channel(r->chan);
    if (err != ESP_OK) return to_errno(err);
    r->chan = NULL;
    return 0;
}

#else /* RECEIVER_TOTAL == 0: a transmit-only board links no receiver */

int duneos_hal_ir_rx_set_timeout(duneos_hal_ir_rx_id_t id, uint32_t timeout_us)
{
    (void)id; (void)timeout_us;
    return -ENODEV;
}

int duneos_hal_ir_rx_start(duneos_hal_ir_rx_id_t id, int pin, uint32_t timeout_us,
                           const duneos_hal_ir_rx_ops_t *ops, void *ctx)
{
    (void)id; (void)pin; (void)timeout_us; (void)ops; (void)ctx;
    return -ENODEV;
}

int duneos_hal_ir_rx_stop(duneos_hal_ir_rx_id_t id)
{
    (void)id;
    return 0;
}
#endif

/* ----- transmit ---------------------------------------------------------- */

/* The words are packed into RMT symbols from the transmit interrupt as the
 * hardware drains (rf_tx_pack), so a frame of any length needs no symbol array
 * and a run of 32768 us or more is split into several symbols, never clamped. */
typedef struct {
    rmt_channel_handle_t chan;
    rmt_encoder_handle_t enc;
    osal_sem_t           done;     /* given by the driver's done interrupt: the wait logs nothing */
} tx_dev_t;

static tx_dev_t    *s_tx;
static rf_tx_pack_t s_tx_pack;

static size_t pack_encode(rf_tx_pack_t *pack, const void *data, size_t data_size,
                          size_t written, size_t free_syms,
                          rmt_symbol_word_t *symbols, bool *done)
{
    if (written == 0) rf_tx_pack_init(pack, data, data_size / sizeof(uint32_t));
    uint32_t tmp[16];
    size_t   n = 0;
    bool     fin = false;
    while (n < free_syms && !fin) {
        size_t room = free_syms - n < 16 ? free_syms - n : 16;
        size_t got = rf_tx_pack_step(pack, tmp, room, &fin);
        for (size_t i = 0; i < got; i++) symbols[n + i].val = tmp[i];
        n += got;
        if (got == 0) break;
    }
    *done = fin;
    return n;
}

static size_t ir_encode(const void *data, size_t data_size, size_t written,
                        size_t free_syms, rmt_symbol_word_t *symbols, bool *done,
                        void *arg)
{
    (void)arg;
    return pack_encode(&s_tx_pack, data, data_size, written, free_syms, symbols, done);
}

static bool tx_done_isr(rmt_channel_handle_t chan, const rmt_tx_done_event_data_t *ev, void *user)
{
    (void)chan; (void)ev;
    bool woken = false;
    osal_sem_give_from_isr((osal_sem_t)user, &woken);
    return woken;
}

static void tx_close(tx_dev_t **slot)
{
    tx_dev_t *d = *slot;
    if (!d) return;
    (void)rmt_disable(d->chan);
    if (d->enc) rmt_del_encoder(d->enc);
    rmt_del_channel(d->chan);
    osal_sem_destroy(d->done);
    free(d);
    *slot = NULL;
}

static int tx_open(tx_dev_t **slot, int pin, rmt_encode_simple_cb_t encode)
{
    if (*slot) return -EBUSY;
    if (pin < 0) return -EINVAL;

    tx_dev_t *d = calloc(1, sizeof(*d));
    if (!d) return -ENOMEM;
    d->done = osal_sem_create_binary();
    if (!d->done) {
        free(d);
        return -ENOMEM;
    }

    const rmt_tx_channel_config_t cfg = {
        .gpio_num          = (gpio_num_t)pin,
        .clk_src           = RMT_CLK_SRC_DEFAULT,
        .resolution_hz     = s_resolution_hz,
        .mem_block_symbols = 64,
        .trans_queue_depth = 1,
        .flags             = { .init_level = 0 },
    };
    esp_err_t err = rmt_new_tx_channel(&cfg, &d->chan);
    if (err != ESP_OK) {
        osal_sem_destroy(d->done);
        free(d);
        return to_errno(err);
    }

    const rmt_simple_encoder_config_t ecfg = {
        .callback       = encode,
        .min_chunk_size = 64,
    };
    const rmt_tx_event_callbacks_t cbs = { .on_trans_done = tx_done_isr };
    err = rmt_new_simple_encoder(&ecfg, &d->enc);
    if (err == ESP_OK) err = rmt_tx_register_event_callbacks(d->chan, &cbs, d->done);
    if (err == ESP_OK) err = rmt_enable(d->chan);
    if (err != ESP_OK) {
        tx_close(&d);
        return to_errno(err);
    }
    *slot = d;
    return 0;
}

/* Waits for the frame on the done interrupt, in slices: no call into the driver times out,
 * so nothing is logged however long the frame lasts. A frame that is cancelled or stalls
 * is stopped with rmt_disable(), which silences the interrupt and parks the line at the
 * end-of-transmit level before it returns; the channel is enabled again for the next one. */
static int tx_wait_done(tx_dev_t *d, uint64_t us, const duneos_hal_tx_wait_t *w)
{
    uint64_t total_ms = us / 1000u + 1000u;
    if (total_ms > INT32_MAX) total_ms = INT32_MAX;

    uint64_t waited = 0;
    for (;;) {
        uint64_t left = total_ms - waited;
        uint32_t slice = (!w || w->slice_ms == 0 || left < w->slice_ms) ? (uint32_t)left
                                                                       : w->slice_ms;
        if (osal_sem_take(d->done, slice) == 0) {
            (void)rmt_tx_wait_all_done(d->chan, 10);   /* the transaction is already queued back */
            return 0;
        }
        waited += slice;
        int rc = -ETIMEDOUT;
        if (waited < total_ms && w && w->slice_ms) {
            if (w->go_on(w->ctx)) continue;
            rc = -EINTR;
        }
        (void)rmt_disable(d->chan);
        (void)rmt_tx_wait_all_done(d->chan, 0);
        (void)rmt_enable(d->chan);
        (void)osal_sem_take(d->done, 0);
        return rc;
    }
}

int duneos_hal_ir_tx_claim(int pin)
{
    return tx_open(&s_tx, pin, ir_encode);
}

int duneos_hal_ir_tx_release(void)
{
    tx_close(&s_tx);
    return 0;
}

int duneos_hal_ir_tx_send(uint32_t carrier_hz, uint32_t duty_pct,
                          const uint32_t *words, size_t n,
                          const duneos_hal_tx_wait_t *wait)
{
    if (!s_tx) return -EINVAL;
    if (!words || n == 0) return -EINVAL;
    if (duty_pct < 1 || duty_pct > 99) return -EINVAL;

    uint64_t us = rf_tx_total_us(words, n);
    if (us == 0) return -EINVAL;

    const rmt_carrier_config_t carrier = {
        .frequency_hz = carrier_hz,
        .duty_cycle   = (float)duty_pct / 100.0f,
        .flags        = { .polarity_active_low = 0, .always_on = 0 },
    };
    esp_err_t err = rmt_apply_carrier(s_tx->chan, carrier_hz ? &carrier : NULL);
    if (err != ESP_OK) return to_errno(err);

    (void)osal_sem_take(s_tx->done, 0);
    const rmt_transmit_config_t tx = { .loop_count = 0 };
    err = rmt_transmit(s_tx->chan, s_tx->enc, words, n * sizeof(uint32_t), &tx);
    if (err != ESP_OK) return to_errno(err);

    return tx_wait_done(s_tx, us, wait);
}

/* ----- sub-GHz transmit -------------------------------------------------- */

#ifdef CONFIG_DUNEOS_DRV_SUBGHZ_RX
static tx_dev_t    *s_rf;
static rf_tx_pack_t s_rf_pack;

static size_t rf_encode(const void *data, size_t data_size, size_t written,
                        size_t free_syms, rmt_symbol_word_t *symbols, bool *done,
                        void *arg)
{
    (void)arg;
    return pack_encode(&s_rf_pack, data, data_size, written, free_syms, symbols, done);
}

int duneos_hal_rf_tx_claim(int pin)
{
    return tx_open(&s_rf, pin, rf_encode);
}

int duneos_hal_rf_tx_release(void)
{
    tx_close(&s_rf);
    return 0;
}

int duneos_hal_rf_tx_send(const void *words, size_t n, const duneos_hal_tx_wait_t *wait)
{
    if (!s_rf || !words || n == 0) return -EINVAL;

    uint64_t us = rf_tx_total_us(words, n);
    if (us == 0) return -EINVAL;

    (void)osal_sem_take(s_rf->done, 0);
    const rmt_transmit_config_t tx = { .loop_count = 0, .flags = { .eot_level = 0 } };
    esp_err_t err = rmt_transmit(s_rf->chan, s_rf->enc, words, n * sizeof(uint32_t), &tx);
    if (err != ESP_OK) return to_errno(err);

    return tx_wait_done(s_rf, us, wait);
}
#else
int duneos_hal_rf_tx_claim(int pin) { (void)pin; return -ENODEV; }
int duneos_hal_rf_tx_release(void) { return 0; }
int duneos_hal_rf_tx_send(const void *words, size_t n, const duneos_hal_tx_wait_t *wait)
{
    (void)words; (void)n; (void)wait;
    return -ENODEV;
}
#endif

/* Tells the probe which backend is linked. */
__attribute__((weak)) const char duneos_hal_periph_idf_marker = 1;
