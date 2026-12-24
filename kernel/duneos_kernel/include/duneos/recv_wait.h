#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "duneos/supervisor.h"

/*
 * The wait of duneos_recv. One queue wait, however long: a stop request posts a
 * wake marker (a message with len 0, which duneos_send never produces) into the
 * target's mailbox, so an idle daemon sleeps through its whole timeout in a single
 * wait and still ends at once when it is stopped. Pure, over injected operations,
 * so tests/host/test_recv_wait.c compiles the shipped source.
 */
typedef struct {
    /* 0 when a message was read into `out`; -1 on timeout. */
    int      (*receive)(void *ctx, duneos_msg_t *out, uint32_t timeout_ms);
    /* True when a signal was delivered here: the call returns its EINTR form. A
     * stop that ends the app does not return. */
    bool     (*signal_point)(void *ctx);
    uint32_t (*now_ms)(void *ctx);
} duneos_recv_ops_t;

#define DUNEOS_RECV_FOREVER UINT32_MAX

/* The length of a message that carries no payload: a stop's wake-up. */
#define DUNEOS_RECV_WAKE_LEN 0

/* Fills `out` with the marker a stop posts. */
void duneos_recv_wake_msg(duneos_msg_t *out);

/* The message length, or -1 with *err set (EINTR when a signal was delivered; 0
 * for a plain timeout). */
int duneos_recv_wait(const duneos_recv_ops_t *ops, void *ctx, duneos_msg_t *out,
                     uint32_t timeout_ms, int *err);
