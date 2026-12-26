#pragma once

/*
 * The quadrature counting engine of hal_encoder.c on hal/pcnt_ll.h (ADR 085). Header only, no SDK
 * call but the LL functions: the host suite compiles this text against a register fake.
 *
 * Two PCNT units count the same two lines. The first one interrupts on every whole detent: its five
 * comparators sit at 0, +/-D and +/-2D (D counts per detent), and it starts again from zero at
 * +/-2D. The second one is the position: it runs over the whole 16-bit range and nobody has to serve
 * it, so an interrupt held off (a flash write stops the cache, and the handler is in flash) delays
 * the detents and loses none. ESP-IDF's driver counts with one unit and adds the limits up in its
 * interrupt: held off for more than one turn of that unit it loses counts.
 */

#include <stdbool.h>
#include <stdint.h>

#include "hal/pcnt_ll.h"
#ifndef LL_PCNT_HOST_TEST
#include "ll_idf.h"
#endif

#define LL_ENC_UNIT_EVENTS    0u
#define LL_ENC_UNIT_POSITION  1u
#define LL_ENC_CHAN_A         0u
#define LL_ENC_CHAN_B         1u

/* The position unit starts again from zero at each end of its range, so two readings of it are
 * compared modulo this span. */
#define LL_ENC_POSITION_SPAN  PCNT_LL_MAX_LIM

typedef struct {
    int16_t last;       /* the position unit, at the last reading */
    int32_t position;   /* counts since ll_enc_start, wraps like the decoder expects */
} ll_enc_t;

/* x4 decoding: every edge of both lines counts, the other line gives the direction (CW = A leads:
 * 00, 10, 11, 01). */
static inline void ll_enc_unit_setup(pcnt_dev_t *hw, uint32_t unit, int limit, uint32_t filter_ticks)
{
    pcnt_ll_disable_all_events(hw, unit);
    pcnt_ll_enable_glitch_filter(hw, unit, false);
    pcnt_ll_set_high_limit_value(hw, unit, limit);
    pcnt_ll_set_low_limit_value(hw, unit, -limit);
    if (filter_ticks > 0 && filter_ticks <= PCNT_LL_MAX_GLITCH_WIDTH) {
        pcnt_ll_set_glitch_filter_thres(hw, unit, filter_ticks);
        pcnt_ll_enable_glitch_filter(hw, unit, true);
    }
    pcnt_ll_set_edge_action(hw, unit, LL_ENC_CHAN_A,
                            PCNT_CHANNEL_EDGE_ACTION_INCREASE, PCNT_CHANNEL_EDGE_ACTION_DECREASE);
    pcnt_ll_set_level_action(hw, unit, LL_ENC_CHAN_A,
                             PCNT_CHANNEL_LEVEL_ACTION_INVERSE, PCNT_CHANNEL_LEVEL_ACTION_KEEP);
    pcnt_ll_set_edge_action(hw, unit, LL_ENC_CHAN_B,
                            PCNT_CHANNEL_EDGE_ACTION_INCREASE, PCNT_CHANNEL_EDGE_ACTION_DECREASE);
    pcnt_ll_set_level_action(hw, unit, LL_ENC_CHAN_B,
                             PCNT_CHANNEL_LEVEL_ACTION_KEEP, PCNT_CHANNEL_LEVEL_ACTION_INVERSE);
}

/* Both units configured and stopped, no interrupt enabled. `detent` is the counts of one detent;
 * a filter the hardware cannot do (or 0) leaves the lines unfiltered. */
static inline void ll_enc_setup(pcnt_dev_t *hw, int detent, uint32_t filter_ticks)
{
    pcnt_ll_stop_count(hw, LL_ENC_UNIT_EVENTS);
    pcnt_ll_stop_count(hw, LL_ENC_UNIT_POSITION);

    ll_enc_unit_setup(hw, LL_ENC_UNIT_EVENTS, 2 * detent, filter_ticks);
    pcnt_ll_set_thres_value(hw, LL_ENC_UNIT_EVENTS, 1, detent);
    pcnt_ll_set_thres_value(hw, LL_ENC_UNIT_EVENTS, 0, -detent);
    pcnt_ll_enable_thres_event(hw, LL_ENC_UNIT_EVENTS, 1, true);
    pcnt_ll_enable_thres_event(hw, LL_ENC_UNIT_EVENTS, 0, true);
    pcnt_ll_enable_zero_cross_event(hw, LL_ENC_UNIT_EVENTS, true);
    pcnt_ll_enable_high_limit_event(hw, LL_ENC_UNIT_EVENTS, true);
    pcnt_ll_enable_low_limit_event(hw, LL_ENC_UNIT_EVENTS, true);

    /* The two limit comparators are what brings the counter back to zero at the ends of its range;
     * this unit's interrupt stays off. */
    ll_enc_unit_setup(hw, LL_ENC_UNIT_POSITION, LL_ENC_POSITION_SPAN, filter_ticks);
    pcnt_ll_enable_high_limit_event(hw, LL_ENC_UNIT_POSITION, true);
    pcnt_ll_enable_low_limit_event(hw, LL_ENC_UNIT_POSITION, true);
}

static inline void ll_enc_stop(pcnt_dev_t *hw)
{
    pcnt_ll_enable_intr(hw, PCNT_LL_UNIT_WATCH_EVENT(LL_ENC_UNIT_EVENTS), false);
    pcnt_ll_stop_count(hw, LL_ENC_UNIT_EVENTS);
    pcnt_ll_stop_count(hw, LL_ENC_UNIT_POSITION);
}

/* Counts from zero. The limits and thresholds take effect at the clear. The caller keeps other
 * interrupts out, so no edge falls between the two starts and the units stay in step. */
static inline void ll_enc_start(pcnt_dev_t *hw, ll_enc_t *e)
{
    pcnt_ll_clear_count(hw, LL_ENC_UNIT_EVENTS);
    pcnt_ll_clear_count(hw, LL_ENC_UNIT_POSITION);
    e->last = 0;
    e->position = 0;
    pcnt_ll_clear_intr_status(hw, PCNT_LL_UNIT_WATCH_EVENT(LL_ENC_UNIT_EVENTS));
    pcnt_ll_enable_intr(hw, PCNT_LL_UNIT_WATCH_EVENT(LL_ENC_UNIT_EVENTS), true);
    pcnt_ll_start_count(hw, LL_ENC_UNIT_POSITION);
    pcnt_ll_start_count(hw, LL_ENC_UNIT_EVENTS);
}

/* One caller at a time: the interrupt handler, or a task that keeps it out. */
static inline int32_t ll_enc_position(pcnt_dev_t *hw, ll_enc_t *e)
{
    int32_t now = pcnt_ll_get_count(hw, LL_ENC_UNIT_POSITION);
    int32_t moved = now - e->last;
    if (moved > LL_ENC_POSITION_SPAN / 2)
        moved -= LL_ENC_POSITION_SPAN;
    else if (moved < -(LL_ENC_POSITION_SPAN / 2))
        moved += LL_ENC_POSITION_SPAN;
    e->last = (int16_t)now;
    e->position = (int32_t)((uint32_t)e->position + (uint32_t)moved);
    return e->position;
}

/* The handler's half: false when the interrupt was not this unit's. The status is cleared before the
 * position is read, so an edge that falls in between raises the interrupt again. */
static inline bool ll_enc_isr(pcnt_dev_t *hw, ll_enc_t *e, int32_t *position)
{
    uint32_t mine = pcnt_ll_get_intr_status(hw) & PCNT_LL_UNIT_WATCH_EVENT(LL_ENC_UNIT_EVENTS);
    if (!mine)
        return false;
    pcnt_ll_clear_intr_status(hw, mine);
    *position = ll_enc_position(hw, e);
    return true;
}
