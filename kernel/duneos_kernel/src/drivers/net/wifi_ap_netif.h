#pragma once

/*
 * The WiFi soft-AP link driver (WIFI-AP-01, ADR 013 addendum, ADR 079).
 *
 * Registers "ap0" with the netdev registry, which owns its lwIP interface, its
 * address and its DHCP server. The interface is listed from registration on and its
 * lwIP netif exists only while the AP link is up; an address and a DHCP server a
 * daemon configured survive a stop. It touches lwIP, hal_wifi and netdev only, never
 * an esp_* or dhcps_* name, so the host suite compiles the shipped source against a
 * fake lwIP and fake seams. The AP never carries the default route: it has no gateway.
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

/* List "ap0" with the registry, link down. Idempotent. 0 or -errno. */
int wifi_ap_netif_register(const uint8_t mac[6]);

/* Hook the AP receive callback and bring the link up. Unless link_only, first
 * apply the defaults above (address, then DHCP pool .2-.9, no router), which the
 * stop then removes; with link_only no address or server is touched. The radio's
 * AP must already be up. 0 or -errno; a failure leaves the link down. */
int wifi_ap_netif_start(const uint8_t mac[6], bool link_only);

/* Take the link down and unhook the receive callback; remove the defaults when
 * the start applied them. Not an error when it is not started. */
void wifi_ap_netif_stop(void);

/* The address leased to mac as text (at least 16 bytes): 0, or -ENOENT. */
int wifi_ap_netif_lease(const uint8_t mac[6], char ip[16]);

/* The address and netmask of "ap0" as text (16 bytes each), empty with none. */
void wifi_ap_netif_address(char ip[16], char netmask[16]);
