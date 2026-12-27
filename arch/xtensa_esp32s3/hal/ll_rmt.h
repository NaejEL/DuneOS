#pragma once

/*
 * The RMT block shared by hal_ir.c and hal_ledstrip.c (ADR 085): which channel is whose, one clock
 * gate, one interrupt. The engines are ll_rmt_xfer.h. Task context only, unless said otherwise;
 * a caller serialises the calls on one channel. 0 on success, -errno on failure.
 */

#include "ll_rmt_xfer.h"

#include "duneos/osal.h"

typedef struct ll_rmt_link {
    struct ll_rmt_link *next;
    bool              (*service)(struct ll_rmt_link *link);   /* interrupt; true when it woke a task */
} ll_rmt_link_t;

typedef struct {
    ll_rmt_link_t link;
    ll_rmt_tx_t   x;
    osal_sem_t    done;         /* given by the interrupt when a frame has left */
    uint8_t       blocks;       /* 0: closed */
    int8_t        pin;
} ll_rmt_out_t;

/* Takes a transmitter with `blocks` memory blocks, or fewer when that many are not free side by side.
 * The pin idles low. -EBUSY with no channel left, -ENOMEM, -EINVAL for a clock it cannot divide. */
int  ll_rmt_out_open(ll_rmt_out_t *o, int pin, uint32_t resolution_hz, unsigned blocks);
void ll_rmt_out_close(ll_rmt_out_t *o);

/* 0 Hz: no carrier. Between two frames. */
void ll_rmt_out_carrier(ll_rmt_out_t *o, uint32_t hz, uint32_t duty_pct);

/* Starts a frame; `done` is given when it has left. After ll_rmt_out_stop returns, nothing calls
 * `fill` any more, the line is low and the next frame can start. */
void ll_rmt_out_start(ll_rmt_out_t *o, ll_rmt_fill_t fill, void *arg);
void ll_rmt_out_stop(ll_rmt_out_t *o);

#if SOC_RMT_SUPPORT_RX_PINGPONG

/* From the interrupt: the symbols of a frame in pieces, `last` with the piece that ends it. */
typedef bool (*ll_rmt_symbols_t)(void *arg, const uint32_t *symbols, size_t n, bool last);

typedef struct {
    ll_rmt_link_t     link;
    ll_rmt_rx_t       x;
    ll_rmt_symbols_t  got;
    void             *arg;
    volatile uint32_t idle_ticks;    /* taken at the next frame */
    uint8_t           filter_ticks;
    bool              open;
} ll_rmt_in_t;

/* Takes a receiver on `pin` and waits for frames until the close. filter_ns: shorter pulses are
 * not seen; idle_ticks: a level held this long ends a frame, at most RMT_LL_MAX_IDLE_VALUE. */
int  ll_rmt_in_open(ll_rmt_in_t *in, int pin, uint32_t resolution_hz, uint32_t filter_ns,
                    uint32_t idle_ticks, ll_rmt_symbols_t got, void *arg);
void ll_rmt_in_close(ll_rmt_in_t *in);

#endif
