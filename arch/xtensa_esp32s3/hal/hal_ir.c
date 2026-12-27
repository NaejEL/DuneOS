/*
 * Infrared HAL backend — duneos/hal_ir.h on DuneOS's own RMT channels (ll_rmt.h), not on ESP-IDF's
 * esp_driver_rmt (ADR 085).
 *
 * The RMT samples the pin at 1 MHz into level/duration symbols and ends a capture once the line holds
 * one level for the timeout. A frame longer than the channel's memory arrives in pieces; the
 * callback walks each piece in the interrupt, which arms the next capture itself, so no task sits
 * between two frames.
 *
 * The transmitter runs the mirror image on a channel of its own: the LIRC mode2 words go out at the
 * same 1 µs tick, with a carrier applied to the pulse (high) runs so the demodulating receiver on the
 * far side sees them (ADR 009 criterion 2 — the µs timing and the carrier only exist in this
 * peripheral).
 */
#include "duneos/hal_ir.h"
#include "duneos/osal.h"
#include "duneos/rf_tx_pack.h"
#include "sdkconfig.h"

#include "ll_rmt.h"

#include <errno.h>
#include <stdlib.h>

/* 1 tick = 1 µs, so a symbol duration is already in microseconds and the
 * 15-bit idle threshold bounds the timeout at 32767 µs. */
#define IR_TICKS_PER_SECOND 1000000u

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

#if RECEIVER_TOTAL > 0
#if !SOC_RMT_SUPPORT_RX_PINGPONG
#error "ll_rmt.h receives on chips whose RMT can wrap its memory; the plain ESP32 cannot, and no board of it declares a receiver"
#endif

/* Below the ~3.2 µs the 8-bit filter reaches at the 80 MHz APB clock; every IR
 * mark and space is hundreds of microseconds, so nothing real is filtered. */
static const uint32_t s_glitch_ns = 3000;

/* An RMT word: two runs, each a 15-bit duration and a level. */
#define RUN_TICKS(run) ((run) & 0x7FFFu)
#define RUN_LEVEL(run) ((int)(((run) >> 15) & 1u))

typedef struct {
    ll_rmt_in_t                   in;
    const duneos_hal_ir_rx_ops_t *ops;
    void                         *ctx;
} rx_inst_t;

static rx_inst_t s_rx[RECEIVER_TOTAL];

static rx_inst_t *rx_inst(duneos_hal_ir_rx_id_t id)
{
    return (unsigned)id < RECEIVER_TOTAL ? &s_rx[id] : NULL;
}

static bool on_symbols(void *arg, const uint32_t *symbols, size_t n, bool last)
{
    rx_inst_t *r = arg;
    for (size_t i = 0; i < n; i++) {
        uint32_t then = symbols[i] >> 16;
        r->ops->run(r->ctx, RUN_LEVEL(symbols[i]), RUN_TICKS(symbols[i]));
        r->ops->run(r->ctx, RUN_LEVEL(then), RUN_TICKS(then));
    }
    if (last)
        return r->ops->frame_end(r->ctx);
    return r->ops->chunk_end ? r->ops->chunk_end(r->ctx) : false;
}

int duneos_hal_ir_rx_set_timeout(duneos_hal_ir_rx_id_t id, uint32_t timeout_us)
{
    rx_inst_t *r = rx_inst(id);
    if (!r || timeout_us == 0 || timeout_us > RMT_LL_MAX_IDLE_VALUE) return -EINVAL;
    r->in.idle_ticks = timeout_us;
    return 0;
}

int duneos_hal_ir_rx_start(duneos_hal_ir_rx_id_t id, int pin, uint32_t timeout_us,
                           const duneos_hal_ir_rx_ops_t *ops, void *ctx)
{
    rx_inst_t *r = rx_inst(id);
    if (!r) return -EINVAL;
    if (r->in.open) return -EBUSY;
    if (!ops || !ops->run || !ops->frame_end) return -EINVAL;
    r->ops = ops;
    r->ctx = ctx;
    return ll_rmt_in_open(&r->in, pin, IR_TICKS_PER_SECOND, s_glitch_ns, timeout_us, on_symbols, r);
}

int duneos_hal_ir_rx_stop(duneos_hal_ir_rx_id_t id)
{
    rx_inst_t *r = rx_inst(id);
    if (!r) return -EINVAL;
    ll_rmt_in_close(&r->in);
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
    ll_rmt_out_t out;
    rf_tx_pack_t pack;
} tx_dev_t;

/* Memory a transmitter asks for: a longer ring rides out a longer wait of the interrupt. */
#define SEND_SYMBOLS 64u
#define SEND_BLOCKS  ((SEND_SYMBOLS + SOC_RMT_MEM_WORDS_PER_CHANNEL - 1u) / SOC_RMT_MEM_WORDS_PER_CHANNEL)

static tx_dev_t *s_tx;

static size_t pack_fill(void *arg, uint32_t *symbols, size_t room, bool *done)
{
    return rf_tx_pack_step(arg, symbols, room, done);
}

static void tx_close(tx_dev_t **slot)
{
    tx_dev_t *d = *slot;
    if (!d) return;
    ll_rmt_out_close(&d->out);
    free(d);
    *slot = NULL;
}

static int tx_open(tx_dev_t **slot, int pin)
{
    if (*slot) return -EBUSY;
    tx_dev_t *d = calloc(1, sizeof(*d));
    if (!d) return -ENOMEM;
    int rc = ll_rmt_out_open(&d->out, pin, IR_TICKS_PER_SECOND, SEND_BLOCKS);
    if (rc != 0) {
        free(d);
        return rc;
    }
    *slot = d;
    return 0;
}

/* Waits for the frame on the done interrupt, in slices. A frame that is cancelled or stalls is
 * stopped, which parks the line low and leaves the channel ready for the next one. */
static int tx_wait_done(tx_dev_t *d, uint64_t us, const duneos_hal_tx_wait_t *w)
{
    uint64_t total_ms = us / 1000u + 1000u;
    if (total_ms > INT32_MAX) total_ms = INT32_MAX;

    uint64_t waited = 0;
    for (;;) {
        uint64_t left = total_ms - waited;
        uint32_t slice = (!w || w->slice_ms == 0 || left < w->slice_ms) ? (uint32_t)left
                                                                       : w->slice_ms;
        if (osal_sem_take(d->out.done, slice) == 0)
            return 0;
        waited += slice;
        int rc = -ETIMEDOUT;
        if (waited < total_ms && w && w->slice_ms) {
            if (w->go_on(w->ctx)) continue;
            rc = -EINTR;
        }
        ll_rmt_out_stop(&d->out);
        return rc;
    }
}

static int tx_send(tx_dev_t *d, const void *words, size_t n, uint64_t us, const duneos_hal_tx_wait_t *wait)
{
    rf_tx_pack_init(&d->pack, words, n);
    ll_rmt_out_start(&d->out, pack_fill, &d->pack);
    return tx_wait_done(d, us, wait);
}

int duneos_hal_ir_tx_claim(int pin)
{
    return tx_open(&s_tx, pin);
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

    ll_rmt_out_carrier(&s_tx->out, carrier_hz, duty_pct);
    return tx_send(s_tx, words, n, us, wait);
}

/* ----- sub-GHz transmit -------------------------------------------------- */

#ifdef CONFIG_DUNEOS_DRV_SUBGHZ_RX
static tx_dev_t *s_rf;

int duneos_hal_rf_tx_claim(int pin)
{
    return tx_open(&s_rf, pin);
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
    return tx_send(s_rf, words, n, us, wait);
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
