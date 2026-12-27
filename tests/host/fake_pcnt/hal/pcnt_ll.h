#pragma once

/* A register-level model of the pulse counter for tests/host/test_hal_ll_pcnt.c: the LL names the
 * engine calls, and fake_edge(), which moves one line and counts it the way the hardware does. */

#include <limits.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

typedef enum { PCNT_CHANNEL_EDGE_ACTION_HOLD, PCNT_CHANNEL_EDGE_ACTION_INCREASE, PCNT_CHANNEL_EDGE_ACTION_DECREASE } pcnt_channel_edge_action_t;
typedef enum { PCNT_CHANNEL_LEVEL_ACTION_KEEP, PCNT_CHANNEL_LEVEL_ACTION_INVERSE, PCNT_CHANNEL_LEVEL_ACTION_HOLD } pcnt_channel_level_action_t;

#define PCNT_LL_MAX_GLITCH_WIDTH 1023
#define PCNT_LL_MAX_LIM          SHRT_MAX
#define PCNT_LL_UNIT_WATCH_EVENT(unit_id) (1u << (unit_id))
#define FAKE_UNITS 4

typedef struct {
    int      pos[2], neg[2], high[2], low[2];       /* actions, per channel */
    int      set_h, set_l, set_t[2];                /* written; taken at the clear */
    int      h, l, t[2];
    bool     en_h, en_l, en_z, en_t[2], filter;
    uint32_t filter_thres;
    int      count;
    bool     stopped;
} fake_unit_t;

typedef struct {
    fake_unit_t u[FAKE_UNITS];
    uint32_t    int_raw, int_ena;
    bool        line[2];
} pcnt_dev_t;

static inline void pcnt_ll_set_edge_action(pcnt_dev_t *hw, uint32_t unit, uint32_t ch, pcnt_channel_edge_action_t pos, pcnt_channel_edge_action_t neg)
{ hw->u[unit].pos[ch] = pos; hw->u[unit].neg[ch] = neg; }
static inline void pcnt_ll_set_level_action(pcnt_dev_t *hw, uint32_t unit, uint32_t ch, pcnt_channel_level_action_t high, pcnt_channel_level_action_t low)
{ hw->u[unit].high[ch] = high; hw->u[unit].low[ch] = low; }
static inline int pcnt_ll_get_count(pcnt_dev_t *hw, uint32_t unit) { return hw->u[unit].count; }
static inline void pcnt_ll_stop_count(pcnt_dev_t *hw, uint32_t unit) { hw->u[unit].stopped = true; }
static inline void pcnt_ll_start_count(pcnt_dev_t *hw, uint32_t unit) { hw->u[unit].stopped = false; }
static inline void pcnt_ll_clear_count(pcnt_dev_t *hw, uint32_t unit)
{
    fake_unit_t *u = &hw->u[unit];
    u->count = 0;
    u->h = u->set_h; u->l = u->set_l; u->t[0] = u->set_t[0]; u->t[1] = u->set_t[1];
    if (u->en_z) hw->int_raw |= 1u << unit;         /* a clear sits on zero */
}
static inline void pcnt_ll_enable_intr(pcnt_dev_t *hw, uint32_t mask, bool en) { if (en) hw->int_ena |= mask; else hw->int_ena &= ~mask; }
static inline uint32_t pcnt_ll_get_intr_status(pcnt_dev_t *hw) { return hw->int_raw & hw->int_ena; }
static inline void pcnt_ll_clear_intr_status(pcnt_dev_t *hw, uint32_t mask) { hw->int_raw &= ~mask; }
static inline void pcnt_ll_enable_high_limit_event(pcnt_dev_t *hw, uint32_t unit, bool en) { hw->u[unit].en_h = en; }
static inline void pcnt_ll_enable_low_limit_event(pcnt_dev_t *hw, uint32_t unit, bool en) { hw->u[unit].en_l = en; }
static inline void pcnt_ll_enable_zero_cross_event(pcnt_dev_t *hw, uint32_t unit, bool en) { hw->u[unit].en_z = en; }
static inline void pcnt_ll_enable_thres_event(pcnt_dev_t *hw, uint32_t unit, uint32_t t, bool en) { hw->u[unit].en_t[t] = en; }
static inline void pcnt_ll_disable_all_events(pcnt_dev_t *hw, uint32_t unit)
{ fake_unit_t *u = &hw->u[unit]; u->en_h = u->en_l = u->en_z = u->en_t[0] = u->en_t[1] = false; }
static inline void pcnt_ll_set_high_limit_value(pcnt_dev_t *hw, uint32_t unit, int v) { hw->u[unit].set_h = v; }
static inline void pcnt_ll_set_low_limit_value(pcnt_dev_t *hw, uint32_t unit, int v) { hw->u[unit].set_l = v; }
static inline void pcnt_ll_set_thres_value(pcnt_dev_t *hw, uint32_t unit, uint32_t t, int v) { hw->u[unit].set_t[t] = v; }
static inline void pcnt_ll_set_glitch_filter_thres(pcnt_dev_t *hw, uint32_t unit, uint32_t v) { hw->u[unit].filter_thres = v; }
static inline void pcnt_ll_enable_glitch_filter(pcnt_dev_t *hw, uint32_t unit, bool en) { hw->u[unit].filter = en; }

/* Line 0 is A: the edge input of channel 0 and the level input of channel 1. Line 1 is B, crossed. */
static inline void fake_edge(pcnt_dev_t *hw, int line)
{
    hw->line[line] = !hw->line[line];
    bool rise = hw->line[line], other = hw->line[1 - line];
    for (uint32_t i = 0; i < FAKE_UNITS; i++) {
        fake_unit_t *u = &hw->u[i];
        int act = rise ? u->pos[line] : u->neg[line];
        int lvl = other ? u->high[line] : u->low[line];
        if (u->stopped || act == PCNT_CHANNEL_EDGE_ACTION_HOLD || lvl == PCNT_CHANNEL_LEVEL_ACTION_HOLD) continue;
        int d = act == PCNT_CHANNEL_EDGE_ACTION_INCREASE ? 1 : -1;
        if (lvl == PCNT_CHANNEL_LEVEL_ACTION_INVERSE) d = -d;
        u->count += d;
        bool event = (u->en_t[0] && u->count == u->t[0]) || (u->en_t[1] && u->count == u->t[1]) || (u->en_z && u->count == 0);
        /* A limit whose comparator is off does not stop the count, which is what the engine must not rely on. */
        if ((u->en_h && u->count == u->h) || (u->en_l && u->count == u->l)) { u->count = 0; event = true; }
        if (event) hw->int_raw |= 1u << i;
    }
}
