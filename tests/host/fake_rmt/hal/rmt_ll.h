#pragma once

/* The RMT's LL names over the model of test_hal_ll_rmt.c: FAKE_ESP32 (8 channels of 64 words, no
 * stop, no wrapped receive) or the ESP32-S3 (4 transmitters, 4 receivers, 48 words). */

#include "soc/rmt_struct.h"
#include "soc/soc_caps.h"

#define RMT_LL_GET(a)     (RMT_LL_ ## a)
#define RMT_LL_SUPPORT(f) (RMT_LL_SUPPORT_ ## f)
#define RMT_LL_CHANS_PER_INST 8
#define RMT_LL_MAX_FILTER_VALUE 255
#ifdef FAKE_ESP32
#define RMT_LL_TX_CANDIDATES_PER_INST 8
#define RMT_LL_RX_CANDIDATES_PER_INST 8
#define RMT_LL_SUPPORT_ASYNC_STOP     0
#define RMT_LL_SUPPORT_TX_SYNCHRO     0
#define RMT_LL_EVENT_TX_DONE(c)  (1u << ((c) * 3))
#define RMT_LL_EVENT_TX_THRES(c) (1u << ((c) + 24))
#define RMT_LL_EVENT_RX_MASK(c)  (1u << ((c) * 3 + 1))
#else
#define RMT_LL_TX_CANDIDATES_PER_INST 4
#define RMT_LL_RX_CANDIDATES_PER_INST 4
#define RMT_LL_SUPPORT_ASYNC_STOP     1
#define RMT_LL_SUPPORT_TX_SYNCHRO     1
#define RMT_LL_MAX_IDLE_VALUE         32767
#define RMT_LL_EVENT_TX_DONE(c)  (1u << (c))
#define RMT_LL_EVENT_TX_THRES(c) (1u << ((c) + 8))
#define RMT_LL_EVENT_RX_DONE(c)  (1u << ((c) + 16))
#define RMT_LL_EVENT_RX_THRES(c) (1u << ((c) + 24))
#define RMT_LL_EVENT_RX_MASK(c)  (RMT_LL_EVENT_RX_DONE(c) | RMT_LL_EVENT_RX_THRES(c))
#endif
#define RMT_LL_EVENT_TX_MASK(c)  (RMT_LL_EVENT_TX_DONE(c) | RMT_LL_EVENT_TX_THRES(c))

typedef enum { RMT_LL_MEM_LP_MODE_SHUT_DOWN } rmt_ll_mem_lp_mode_t;
typedef enum { RMT_LL_MEM_OWNER_SW, RMT_LL_MEM_OWNER_HW } rmt_ll_mem_owner_t;

static inline void fake_viol(rmt_dev_t *d, const char *why) { d->viol++; d->why = why; }

static inline void rmt_ll_enable_bus_clock(int g, bool en) { (void)g; RMT.bus = en; }
static inline void rmt_ll_reset_register(int g)
{
    (void)g;
    bool bus = RMT.bus;
    int viol = RMT.viol;
    for (int i = 0; i < 8; i++)
        if (RMT.tx[i].running || RMT.rx[i].running) viol++;
    RMT = (rmt_dev_t){ .bus = bus, .viol = viol, .why = "a reset under a running channel" };
}
static inline void rmt_ll_mem_power_by_pmu(rmt_dev_t *d) { d->mem_down = false; }
static inline void rmt_ll_mem_force_low_power(rmt_dev_t *d) { d->mem_down = true; }
static inline void rmt_ll_mem_set_low_power_mode(rmt_dev_t *d, rmt_ll_mem_lp_mode_t m) { (void)d; (void)m; }
static inline void rmt_ll_enable_mem_access_nonfifo(rmt_dev_t *d, bool en) { d->nonfifo = en; }
static inline void rmt_ll_set_group_clock_src(rmt_dev_t *d, uint32_t c, int src, uint32_t i, uint32_t den, uint32_t num)
{ (void)d; (void)c; (void)src; (void)i; (void)den; (void)num; }
static inline void rmt_ll_enable_group_clock(rmt_dev_t *d, bool en) { d->group = en; }
static inline void rmt_ll_tx_clear_sync_group(rmt_dev_t *d) { (void)d; }
static inline void rmt_ll_enable_interrupt(rmt_dev_t *d, uint32_t m, bool en) { if (en) d->int_ena |= m; else d->int_ena &= ~m; }
static inline void rmt_ll_clear_interrupt_status(rmt_dev_t *d, uint32_t m) { d->int_raw &= ~m; }

static inline void rmt_ll_tx_reset_channels_clock_div(rmt_dev_t *d, uint32_t m) { (void)d; (void)m; }
static inline void rmt_ll_tx_reset_pointer(rmt_dev_t *d, uint32_t c)
{ if (d->tx[c].running) fake_viol(d, "pointer reset while sending"); d->tx[c].rd = 0; d->tx[c].sent = 0; }
static inline void rmt_ll_tx_set_channel_clock_div(rmt_dev_t *d, uint32_t c, uint32_t v) { d->tx[c].div = v; }
static inline void rmt_ll_tx_set_mem_blocks(rmt_dev_t *d, uint32_t c, uint8_t n) { d->tx[c].blocks = n; }
static inline void rmt_ll_tx_set_limit(rmt_dev_t *d, uint32_t c, uint32_t n) { d->tx[c].limit = n; }
static inline void rmt_ll_tx_enable_loop(rmt_dev_t *d, uint32_t c, bool en) { d->tx[c].loop = en; }
static inline void rmt_ll_tx_enable_wrap(rmt_dev_t *d, uint32_t c, bool en) { d->tx[c].wrap = en; }
static inline void rmt_ll_tx_fix_idle_level(rmt_dev_t *d, uint32_t c, uint8_t l, bool en) { (void)en; d->tx[c].idle_level = l; }
static inline void rmt_ll_tx_enable_carrier_modulation(rmt_dev_t *d, uint32_t c, bool en) { d->tx[c].carrier = en; }
static inline void rmt_ll_tx_set_carrier_level(rmt_dev_t *d, uint32_t c, uint8_t l) { (void)d; (void)c; (void)l; }
static inline void rmt_ll_tx_set_carrier_high_low_ticks(rmt_dev_t *d, uint32_t c, uint32_t h, uint32_t l)
{ if (!h || !l || h > 65535 || l > 65535) fake_viol(d, "carrier ticks out of range"); d->tx[c].high = h; d->tx[c].low = l; }
static inline void rmt_ll_tx_enable_carrier_always_on(rmt_dev_t *d, uint32_t c, bool en) { (void)d; (void)c; (void)en; }
static inline void rmt_ll_tx_start(rmt_dev_t *d, uint32_t c)
{
    if (!d->bus || !d->group || !d->nonfifo || d->mem_down) fake_viol(d, "started without clock or memory");
    if (d->tx[c].running) fake_viol(d, "started twice");
    d->tx[c].running = true;
}
static inline void rmt_ll_tx_stop(rmt_dev_t *d, uint32_t c) { d->tx[c].running = false; }
static inline uint32_t rmt_ll_tx_get_interrupt_status(rmt_dev_t *d, uint32_t c) { return d->int_raw & d->int_ena & RMT_LL_EVENT_TX_MASK(c); }
uint32_t rmt_ll_tx_get_interrupt_status_raw(rmt_dev_t *d, uint32_t c);      /* the model moves on */

#ifndef FAKE_ESP32
static inline void rmt_ll_rx_reset_channels_clock_div(rmt_dev_t *d, uint32_t m) { (void)d; (void)m; }
static inline void rmt_ll_rx_reset_pointer(rmt_dev_t *d, uint32_t c) { d->rx[c].wr = 0; d->rx[c].in_half = 0; }
static inline void rmt_ll_rx_set_channel_clock_div(rmt_dev_t *d, uint32_t c, uint32_t v) { d->rx[c].div = v; }
static inline void rmt_ll_rx_set_mem_blocks(rmt_dev_t *d, uint32_t c, uint8_t n) { d->rx[c].blocks = n; }
static inline void rmt_ll_rx_set_mem_owner(rmt_dev_t *d, uint32_t c, rmt_ll_mem_owner_t o) { d->rx[c].owner = o; }
static inline void rmt_ll_rx_set_limit(rmt_dev_t *d, uint32_t c, uint32_t n) { d->rx[c].limit = n; }
static inline void rmt_ll_rx_enable_wrap(rmt_dev_t *d, uint32_t c, bool en) { d->rx[c].wrap = en; }
static inline void rmt_ll_rx_enable_carrier_demodulation(rmt_dev_t *d, uint32_t c, bool en) { d->rx[c].carrier = en; }
static inline void rmt_ll_rx_set_filter_thres(rmt_dev_t *d, uint32_t c, uint32_t v) { d->rx[c].filter = v; }
static inline void rmt_ll_rx_enable_filter(rmt_dev_t *d, uint32_t c, bool en) { d->rx[c].filter_on = en; }
static inline void rmt_ll_rx_set_idle_thres(rmt_dev_t *d, uint32_t c, uint32_t v) { d->rx[c].idle = v; }
static inline void rmt_ll_rx_enable(rmt_dev_t *d, uint32_t c, bool en) { d->rx[c].running = en; }
static inline uint32_t rmt_ll_rx_get_interrupt_status(rmt_dev_t *d, uint32_t c) { return d->int_raw & d->int_ena & RMT_LL_EVENT_RX_MASK(c); }
static inline uint32_t rmt_ll_rx_get_memory_writer_offset(rmt_dev_t *d, uint32_t c) { return d->rx[c].wr; }
#endif
