#pragma once

/*
 * ifconfig's pure half: one interface, or the default route, as the text ifconfig
 * prints. No libc beyond snprintf and no kernel call, so the host suite compiles
 * this file as shipped (tests/host/test_netdev_ifconfig.c).
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct {
    const char *name;
    unsigned    flags;          /* IFF_* */
    bool        has_addr;
    uint32_t    ip, mask;       /* as the kernel stores them: first octet in the low byte */
    bool        has_mac;
    uint8_t     mac[6];
    uint32_t    rx_packets, rx_bytes, rx_errors, rx_dropped;
    uint32_t    tx_packets, tx_bytes, tx_errors, tx_dropped;
} ifc_view_t;

/* The interface's block, every line ended by CR LF. Returns the length written,
 * truncated to fit cap (a terminating NUL is always written when cap > 0). */
size_t ifc_format_iface(char *out, size_t cap, const ifc_view_t *v);

/* "default via <gw> dev <dev>", or "no default route" when dev is NULL. */
size_t ifc_format_default(char *out, size_t cap, const char *dev, uint32_t gw);
