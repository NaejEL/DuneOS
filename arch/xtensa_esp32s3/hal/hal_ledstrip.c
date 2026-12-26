/*
 * Addressable-strip transmitter — duneos/hal_ledstrip.h on DuneOS's own RMT transmitter (ll_rmt.h),
 * not on ESP-IDF's esp_driver_rmt (ADR 085).
 */
#include "duneos/hal_ledstrip.h"
#include "duneos/hal_time.h"
#include "duneos/ledstrip_core.h"
#include "duneos/osal.h"

#include "ll_rmt.h"

#include <errno.h>
#include <stdlib.h>

/* An RMT word: two runs, each a 15-bit duration and a level. */
#define RUN(level, ticks)    (((uint32_t)(level) << 15) | (uint32_t)(ticks))
#define SYMBOL(first, then)  ((first) | ((then) << 16))

typedef struct {
    ll_rmt_out_t   out;
    const uint8_t *bytes;
    uint32_t       bits;
    uint32_t       sent;
    uint32_t       one, zero, latch;
} strip_hw_t;

/* Made at the claim: a strip nobody drives costs a pointer. */
static strip_hw_t *s_hw[DUNEOS_HAL_LEDSTRIP_MAX];

/* One symbol per bit, most significant bit first, then one that holds the line low for the latch.
 * They are made as the hardware drains, so no frame-sized symbol array exists. */
static size_t strip_fill(void *arg, uint32_t *symbols, size_t room, bool *done)
{
    strip_hw_t *hw = arg;
    size_t n = 0;
    while (n < room && hw->sent < hw->bits) {
        uint32_t i = hw->sent++;
        bool one = (hw->bytes[i >> 3] >> (7u - (i & 7u))) & 1u;
        symbols[n++] = one ? hw->one : hw->zero;
    }
    if (n < room) {
        symbols[n++] = hw->latch;
        *done = true;
    }
    return n;
}

int duneos_hal_ledstrip_claim(unsigned id, int pin, unsigned chip)
{
    if (id >= DUNEOS_HAL_LEDSTRIP_MAX || pin < 0) return -EINVAL;
    if (s_hw[id]) return -EBUSY;

    ledstrip_timing_t t;
    int rc = ledstrip_timing((ledstrip_chip_t)chip, LEDSTRIP_RMT_RES_HZ, &t);
    if (rc != 0) return rc;
    strip_hw_t *hw = calloc(1, sizeof(*hw));
    if (!hw) return -ENOMEM;
    hw->one   = SYMBOL(RUN(1, t.t1h), RUN(0, t.t1l));
    hw->zero  = SYMBOL(RUN(1, t.t0h), RUN(0, t.t0l));
    hw->latch = SYMBOL(RUN(0, t.latch), RUN(0, 0));
    rc = ll_rmt_out_open(&hw->out, pin, LEDSTRIP_RMT_RES_HZ, 1);
    if (rc != 0) {
        free(hw);
        return rc;
    }
    s_hw[id] = hw;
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
    strip_hw_t *hw = s_hw[id];
    if (!hw) return -EINVAL;

    hw->bytes = wire;
    hw->bits  = (uint32_t)len * 8u;
    hw->sent  = 0;
    uint64_t t0 = duneos_hal_monotonic_us();
    ll_rmt_out_start(&hw->out, strip_fill, hw);
    uint64_t t1 = duneos_hal_monotonic_us();

    int rc = osal_sem_take(hw->out.done, timeout_ms > INT32_MAX ? INT32_MAX : timeout_ms);
    if (times) {
        times->queue_us = span_us(t0, t1);
        times->wait_us = span_us(t1, duneos_hal_monotonic_us());
    }
    if (rc == 0) return 0;
    /* A frame still in flight would read `wire` after the return; stopped, the strip can be written
     * again. */
    ll_rmt_out_stop(&hw->out);
    return -ETIMEDOUT;
}

int duneos_hal_ledstrip_release(unsigned id)
{
    if (id >= DUNEOS_HAL_LEDSTRIP_MAX) return -EINVAL;
    if (!s_hw[id]) return 0;
    ll_rmt_out_close(&s_hw[id]->out);
    free(s_hw[id]);
    s_hw[id] = NULL;
    return 0;
}
