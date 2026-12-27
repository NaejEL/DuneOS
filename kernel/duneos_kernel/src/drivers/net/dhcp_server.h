#pragma once

/*
 * The DHCP server of an access point (RFC 2131), on lwIP's UDP. Every call is made on the TCP/IP
 * thread. Addresses are in network byte order.
 */

#include <stdbool.h>
#include <stdint.h>

struct netif;
typedef struct dhcp_server dhcp_server_t;

/* Serves first..last on nif, `ip` being its own address, given as the router too when `router`.
 * NULL when there is no memory or no port. */
dhcp_server_t *dhcp_server_start(struct netif *nif, uint32_t ip, uint32_t netmask, uint32_t first, uint32_t last,
                                 bool router);
void dhcp_server_stop(dhcp_server_t *s);

/* The address leased to mac: true and *ip. */
bool dhcp_server_lease(const dhcp_server_t *s, const uint8_t mac[6], uint32_t *ip);
