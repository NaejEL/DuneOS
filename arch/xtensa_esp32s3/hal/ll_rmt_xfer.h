#pragma once

/*
 * The RMT transmit and receive engines on hal/rmt_ll.h (ADR 085). Header only, no SDK call but the
 * LL functions: the host suite compiles this text against a register fake. ll_rmt.c holds what needs
 * the SDK, and the lock: every function marked "locked" is called with it held, because all the
 * channels share one interrupt-enable register.
 *
 * A transmission is a ring of two halves in the channel's own memory. A fill callback writes the
 * symbols straight into it, the threshold interrupt asks for the half just sent, and a zero word ends
 * the frame. A reception is the same ring the other way round.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "ll_idf.h"

#include "hal/rmt_ll.h"
#include "soc/soc_caps.h"

/* Writes at most `room` symbols (level and 15-bit duration, twice) and returns how many; fewer than
 * `room`, or *done, ends the frame. Called from a task for the first symbols, then from the interrupt. */
typedef size_t (*ll_rmt_fill_t)(void *arg, uint32_t *symbols, size_t room, bool *done);

typedef struct {
    rmt_dev_t     *hw;
    uint32_t      *mem;
    ll_rmt_fill_t  fill;
    void          *arg;
    uint16_t       half;        /* symbols */
    uint16_t       off;         /* where the next fill writes: 0 or half */
    uint8_t        ch;
    bool           active;      /* a frame is out: the interrupt may call fill */
    bool           filled;      /* the callback has given its last symbol */
} ll_rmt_tx_t;

/* The registers of a channel nobody has used since the block's reset, or that was stopped. */
static inline void ll_rmt_tx_setup(ll_rmt_tx_t *t, uint32_t div, unsigned blocks)
{
    t->half = (uint16_t)(blocks * SOC_RMT_MEM_WORDS_PER_CHANNEL / 2);
    t->active = false;
    rmt_ll_tx_reset_channels_clock_div(t->hw, 1u << t->ch);
    rmt_ll_tx_reset_pointer(t->hw, t->ch);
    rmt_ll_tx_set_channel_clock_div(t->hw, t->ch, div);
    rmt_ll_tx_set_mem_blocks(t->hw, t->ch, (uint8_t)blocks);
    rmt_ll_tx_set_limit(t->hw, t->ch, t->half);
    rmt_ll_tx_enable_carrier_modulation(t->hw, t->ch, false);
    rmt_ll_tx_enable_loop(t->hw, t->ch, false);
    rmt_ll_tx_enable_wrap(t->hw, t->ch, true);
    rmt_ll_tx_fix_idle_level(t->hw, t->ch, 0, true);
}

/* True once the end marker is in the memory: no more threshold interrupt is wanted. */
static inline bool ll_rmt_tx_refill(ll_rmt_tx_t *t, size_t room)
{
    size_t n = 0;
    uint32_t *at = t->mem + t->off;
    if (!t->filled) {
        n = t->fill(t->arg, at, room, &t->filled);
        if (n < room)
            t->filled = true;
    }
    if (n >= room) {
        t->off = (uint16_t)((t->off + room) % (2u * t->half));
        return false;
    }
    at[n] = 0;
    return true;
}

/* The first symbols, from the task, with no lock: the channel is stopped. */
static inline bool ll_rmt_tx_prepare(ll_rmt_tx_t *t, ll_rmt_fill_t fill, void *arg)
{
    t->fill = fill;
    t->arg = arg;
    t->off = 0;
    t->filled = false;
    rmt_ll_tx_reset_pointer(t->hw, t->ch);
    return ll_rmt_tx_refill(t, 2u * t->half);
}

/* Locked. `ended` is what ll_rmt_tx_prepare returned. */
static inline void ll_rmt_tx_go(ll_rmt_tx_t *t, bool ended)
{
    rmt_ll_clear_interrupt_status(t->hw, RMT_LL_EVENT_TX_MASK(t->ch));
    rmt_ll_enable_interrupt(t->hw, RMT_LL_EVENT_TX_DONE(t->ch), true);
    rmt_ll_enable_interrupt(t->hw, RMT_LL_EVENT_TX_THRES(t->ch), !ended);
    t->active = true;
    rmt_ll_tx_start(t->hw, t->ch);
}

/* Locked. True when the frame has left. */
static inline bool ll_rmt_tx_isr(ll_rmt_tx_t *t)
{
    uint32_t st = rmt_ll_tx_get_interrupt_status(t->hw, t->ch);
    if (!st)
        return false;
    rmt_ll_clear_interrupt_status(t->hw, st);
    if (!t->active)
        return false;
    if ((st & RMT_LL_EVENT_TX_THRES(t->ch)) && ll_rmt_tx_refill(t, t->half))
        rmt_ll_enable_interrupt(t->hw, RMT_LL_EVENT_TX_THRES(t->ch), false);
    if (!(st & RMT_LL_EVENT_TX_DONE(t->ch)))
        return false;
    rmt_ll_enable_interrupt(t->hw, RMT_LL_EVENT_TX_MASK(t->ch), false);
    t->active = false;
    return true;
}

/* Locked. The interrupt calls fill no more. The ESP32 cannot stop a transmitter: its memory is
 * emptied, so it ends at the next symbol, and the caller polls ll_rmt_tx_ended(). */
static inline void ll_rmt_tx_halt(ll_rmt_tx_t *t)
{
    t->active = false;
    rmt_ll_enable_interrupt(t->hw, RMT_LL_EVENT_TX_MASK(t->ch), false);
#if RMT_LL_SUPPORT(ASYNC_STOP)
    rmt_ll_tx_stop(t->hw, t->ch);
#else
    memset(t->mem, 0, 2u * t->half * sizeof(*t->mem));
#endif
}

static inline bool ll_rmt_tx_ended(ll_rmt_tx_t *t)
{
#if RMT_LL_SUPPORT(ASYNC_STOP)
    (void)t;
    return true;
#else
    return rmt_ll_tx_get_interrupt_status_raw(t->hw, t->ch) & RMT_LL_EVENT_TX_DONE(t->ch);
#endif
}

/* `cycle` is the carrier's period in ticks of the block's clock, 0 for no carrier. The carrier is
 * on the high runs only. */
static inline void ll_rmt_tx_carrier(ll_rmt_tx_t *t, uint32_t cycle, uint32_t duty_pct)
{
    if (cycle >= 2) {
        uint32_t high = cycle * duty_pct / 100u;
        if (high == 0)
            high = 1;
        if (high >= cycle)
            high = cycle - 1;
        rmt_ll_tx_set_carrier_level(t->hw, t->ch, 1);
        rmt_ll_tx_set_carrier_high_low_ticks(t->hw, t->ch, high, cycle - high);
        rmt_ll_tx_enable_carrier_always_on(t->hw, t->ch, false);
    }
    rmt_ll_tx_enable_carrier_modulation(t->hw, t->ch, cycle >= 2);
}

#if SOC_RMT_SUPPORT_RX_PINGPONG

typedef struct {
    rmt_dev_t      *hw;
    const uint32_t *mem;
    uint16_t        off;        /* the half to read next: 0 or LL_RMT_RX_HALF */
    uint8_t         ch;
    bool            active;     /* wanted: the interrupt arms the next frame */
} ll_rmt_rx_t;

/* One block, as each receiver has. */
#define LL_RMT_RX_HALF (SOC_RMT_MEM_WORDS_PER_CHANNEL / 2)

static inline void ll_rmt_rx_setup(ll_rmt_rx_t *r, uint32_t div)
{
    r->active = false;
    rmt_ll_rx_reset_channels_clock_div(r->hw, 1u << r->ch);
    rmt_ll_rx_reset_pointer(r->hw, r->ch);
    rmt_ll_rx_set_channel_clock_div(r->hw, r->ch, div);
    rmt_ll_rx_set_mem_blocks(r->hw, r->ch, 1);
    rmt_ll_rx_set_mem_owner(r->hw, r->ch, RMT_LL_MEM_OWNER_HW);
    rmt_ll_rx_set_limit(r->hw, r->ch, LL_RMT_RX_HALF);
    rmt_ll_rx_enable_wrap(r->hw, r->ch, true);
    rmt_ll_rx_enable_carrier_demodulation(r->hw, r->ch, false);
}

/* Locked. Waits for the next frame, which ends when the line has held a level for idle_ticks. */
static inline void ll_rmt_rx_arm(ll_rmt_rx_t *r, uint32_t filter_ticks, uint32_t idle_ticks)
{
    r->off = 0;
    rmt_ll_rx_reset_pointer(r->hw, r->ch);
    rmt_ll_rx_set_mem_owner(r->hw, r->ch, RMT_LL_MEM_OWNER_HW);
    rmt_ll_rx_set_filter_thres(r->hw, r->ch, filter_ticks);
    rmt_ll_rx_enable_filter(r->hw, r->ch, filter_ticks != 0);
    rmt_ll_rx_set_idle_thres(r->hw, r->ch, idle_ticks);
    rmt_ll_enable_interrupt(r->hw, RMT_LL_EVENT_RX_MASK(r->ch), true);
    rmt_ll_rx_enable(r->hw, r->ch, true);
}

/* Locked. */
static inline void ll_rmt_rx_halt(ll_rmt_rx_t *r)
{
    r->active = false;
    rmt_ll_rx_enable(r->hw, r->ch, false);
    rmt_ll_enable_interrupt(r->hw, RMT_LL_EVENT_RX_MASK(r->ch), false);
    rmt_ll_clear_interrupt_status(r->hw, RMT_LL_EVENT_RX_MASK(r->ch));
}

/* Locked. Copies what the interrupt brought into out[LL_RMT_RX_HALF] and returns the count; *last ends
 * the frame. Call it again while *more: a full half and the end of the frame can come together. */
static inline size_t ll_rmt_rx_isr(ll_rmt_rx_t *r, uint32_t *out, bool *last, bool *more)
{
    uint32_t st = rmt_ll_rx_get_interrupt_status(r->hw, r->ch);
    size_t n;
    *last = false;
    *more = false;
    if (st & RMT_LL_EVENT_RX_THRES(r->ch)) {
        rmt_ll_clear_interrupt_status(r->hw, RMT_LL_EVENT_RX_THRES(r->ch));
        n = LL_RMT_RX_HALF;
        *more = st & RMT_LL_EVENT_RX_DONE(r->ch);
    } else if (st & RMT_LL_EVENT_RX_DONE(r->ch)) {
        rmt_ll_clear_interrupt_status(r->hw, RMT_LL_EVENT_RX_DONE(r->ch));
        rmt_ll_rx_enable(r->hw, r->ch, false);
        /* Behind the half being read, the writer has gone round: its threshold came with the end. */
        uint32_t at = rmt_ll_rx_get_memory_writer_offset(r->hw, r->ch);
        n = at >= r->off ? at - r->off : r->off - at;
        if (n > LL_RMT_RX_HALF)
            n = LL_RMT_RX_HALF;
        *last = true;
    } else {
        return 0;
    }
    rmt_ll_rx_set_mem_owner(r->hw, r->ch, RMT_LL_MEM_OWNER_SW);
    for (size_t i = 0; i < n; i++)
        out[i] = r->mem[r->off + i];
    rmt_ll_rx_set_mem_owner(r->hw, r->ch, RMT_LL_MEM_OWNER_HW);
    if (!*last)
        r->off = (uint16_t)(LL_RMT_RX_HALF - r->off);
    return n;
}

#endif
