#pragma once

/*
 * The soft-AP lwIP interface the kernel owns (WIFI-AP-01, ADR 013 addendum).
 *
 * Link-layer glue between a second struct netif, named "ap", and the AP half of
 * the hal_wifi data seam, plus the DHCP server on it (hal_lwip.h). It touches
 * lwIP, hal_wifi and hal_lwip only, never an esp_* or dhcps_* name, so the host
 * suite compiles the shipped source against a fake lwIP and fake seams. The AP
 * is never the default netif: the station keeps the default route.
 */

#include <stdbool.h>
#include <stdint.h>

/* An IPv4 address as lwIP stores it on a little-endian target. */
#define WIFI_AP_IP4(a, b, c, d) \
    ((uint32_t)(a) | (uint32_t)(b) << 8 | (uint32_t)(c) << 16 | (uint32_t)(d) << 24)

#define WIFI_AP_IP          WIFI_AP_IP4(192, 168, 4, 1)
#define WIFI_AP_NETMASK     WIFI_AP_IP4(255, 255, 255, 0)
#define WIFI_AP_POOL_FIRST  WIFI_AP_IP4(192, 168, 4, 2)
#define WIFI_AP_POOL_LAST   WIFI_AP_IP4(192, 168, 4, 9)
#define WIFI_AP_IP_STR      "192.168.4.1"
#define WIFI_AP_NETMASK_STR "255.255.255.0"

/* Add the interface with the fixed address, take it up, hook the AP receive
 * callback and start the DHCP server. The radio's AP must already be up.
 * 0 or -errno; a failure leaves nothing registered. */
int wifi_ap_netif_start(const uint8_t mac[6]);

/* Stop the DHCP server, unhook the receive callback and remove the interface.
 * Not an error when it is not started. */
void wifi_ap_netif_stop(void);

/* The address leased to mac as text (at least 16 bytes): 0, or -ENOENT. */
int wifi_ap_netif_lease(const uint8_t mac[6], char ip[16]);
