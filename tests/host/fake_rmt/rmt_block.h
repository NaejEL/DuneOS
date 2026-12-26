#pragma once
#include <stdbool.h>
#include <stdint.h>

/* What the model of test_hal_ll_rmt.c keeps of one channel and of the block. */
typedef struct {
    uint32_t div, blocks, limit, high, low;
    bool     wrap, carrier, loop, running;
    int      idle_level;
    uint32_t rd, sent;                          /* transmitter */
    uint32_t wr, in_half, filter, idle;         /* receiver */
    bool     filter_on;
    int      owner;
} fake_chan_t;

typedef struct {
    bool        bus, group, nonfifo, mem_down;
    uint32_t    int_raw, int_ena;
    fake_chan_t tx[8], rx[8];
    int         viol;
    const char *why;
} rmt_dev_t;
extern rmt_dev_t RMT;
