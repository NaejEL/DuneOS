#pragma once

/* What DuneOS adds to lwIP through its hooks (LWIP_HOOK_FILENAME, lwipopts.h): lwip_hooks.c. */

#include "lwip/ip_addr.h"
#include "lwip/netif.h"

#include "duneos/lwip_window.h"

struct dhcp_msg;

/* The client identifier (RFC 2132, 9.14), the interface's MAC: a server that keeps an address per
 * identifier gives this board the same one again. */
void duneos_lwip_dhcp_options(const struct netif *netif, u8_t state, struct dhcp_msg *msg, u16_t *len);
#define LWIP_HOOK_DHCP_APPEND_OPTIONS(netif, dhcp, state, msg, msg_type, options_len_ptr) \
    duneos_lwip_dhcp_options(netif, state, msg, options_len_ptr)

/* The first sequence number of a connection (RFC 6528). */
u32_t duneos_lwip_tcp_isn(const ip_addr_t *local_ip, u16_t local_port, const ip_addr_t *remote_ip, u16_t remote_port);
#define LWIP_HOOK_TCP_ISN duneos_lwip_tcp_isn
