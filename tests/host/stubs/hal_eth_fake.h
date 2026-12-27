#pragma once

/*
 * A fake Ethernet HAL (duneos/hal_eth.h) for the host suites: the data-path seam eth_netif.c and
 * drv_eth.c are written against. A test steers `hal_eth_fake` (MAC, link, init result) and reads it
 * back (what was called, in which order, what the stack transmitted); hal_eth_fake_link() and
 * hal_eth_fake_rx() deliver an event or a frame as the HAL's task would.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "duneos/hal_eth.h"

typedef struct {
    int      init_rc, start_rc;
    int      init_calls, start_calls, stop_calls;
    int      tx_calls, tx_rc;
    size_t   tx_bytes;
    uint8_t  tx_last[64];
    uint8_t  mac[6];
    bool     up;
    uint32_t speed;
    bool     full;
    duneos_hal_eth_link_cb_t link_cb;
    duneos_hal_eth_rx_cb_t   rx_cb;
    /* A test sets this hook to observe the moment duneos_hal_eth_init() runs. */
    void   (*on_init)(void);
} hal_eth_fake_t;

extern hal_eth_fake_t hal_eth_fake;

void hal_eth_fake_reset(void);
void hal_eth_fake_link(bool up, uint32_t speed, bool full);
void hal_eth_fake_rx(const uint8_t *frame, size_t len);
void hal_eth_fake_rx_split(const uint8_t *head, size_t head_len, const uint8_t *tail, size_t tail_len);
