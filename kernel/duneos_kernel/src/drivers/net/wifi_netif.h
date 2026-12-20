#pragma once

/*
 * The WiFi STA lwIP interface the kernel owns (ADR 013, Phase 27 N3).
 *
 * Link-layer glue between lwIP's struct netif and the hal_wifi data seam, plus
 * the IP-up bookkeeping duneos_wifi_sta_connect() and duneos_netif_wait_ip()
 * block on. It touches lwIP and hal_wifi only, never an esp_* type, so the host
 * suite compiles the shipped source against a fake lwIP and a fake seam.
 * Starting lwIP's TCP/IP thread goes through hal_lwip_start(), called by drv_wifi.c.
 */

#include <stdbool.h>
#include <stdint.h>

#include "duneos/net.h"

typedef enum {
    WIFI_CONNECT_NONE = 0,   /* no outcome yet for the in-flight attempt */
    WIFI_CONNECT_OK,         /* the interface got an IPv4 address        */
    WIFI_CONNECT_FAIL,       /* the AP dropped us before an address      */
} wifi_connect_result_t;

/* Register the STA interface with lwIP (the TCP/IP thread must be running) and
 * hook the hal_wifi event and RX callbacks. Idempotent. 0 or -errno. */
int wifi_netif_attach(const uint8_t mac[6]);

/* The state duneos_wifi_get_info() reports. ip/gw/netmask are written on the
 * TCP/IP thread; ssid, rssi and mac by drv_wifi.c. */
duneos_net_info_t *wifi_netif_info(void);

bool wifi_netif_has_ip(void);

/* The station's IPv4 address as lwIP stores it, 0 while it has none. */
uint32_t wifi_netif_ipv4(void);

/* Arm an attempt: clears any stale outcome, then waits for the next one. */
void                  wifi_netif_connect_begin(void);
void                  wifi_netif_connect_abort(void);
wifi_connect_result_t wifi_netif_connect_wait(uint32_t timeout_ms);

/* Block until the interface has an address. 0 when it has, -1 on timeout. */
int wifi_netif_wait_ip(uint32_t timeout_ms);

/* Drop the lease and take the link down (duneos_wifi_sta_disconnect). */
void wifi_netif_down(void);
