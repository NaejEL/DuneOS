#pragma once

/*
 * The WiFi station link driver (ADR 013, ADR 079).
 *
 * Registers "wlan0" with the netdev registry, which owns its lwIP interface, its
 * DHCP client (method dhcp, started on carrier) and the default route. This file
 * is the link layer over the hal_wifi data seam, plus the IP-up bookkeeping
 * duneos_wifi_sta_connect() blocks on. It touches lwIP, netdev and hal_wifi only,
 * never an esp_* type, so the host suite compiles the shipped source against a
 * fake lwIP and a fake seam. lwIP is started by netdev_stack_start(), called by
 * drv_wifi.c.
 */

#include <stdbool.h>
#include <stdint.h>

#include "duneos/net.h"

typedef enum {
    WIFI_CONNECT_NONE = 0,   /* no outcome yet for the in-flight attempt */
    WIFI_CONNECT_OK,         /* the interface got an IPv4 address        */
    WIFI_CONNECT_FAIL,       /* the AP dropped us before an address      */
    WIFI_CONNECT_CANCELED,   /* the radio is being torn down             */
    WIFI_CONNECT_STOPPED,    /* the waiting task has a stop pending      */
} wifi_connect_result_t;

/* Register "wlan0" with the registry (lwIP must be started) and hook the hal_wifi
 * event and RX callbacks. Idempotent: after wifi_netif_detach() it puts the lwIP
 * interface back. 0 or -errno. */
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
/* Ends the wait of an attempt in flight with WIFI_CONNECT_CANCELED; no effect when
 * none is. */
void                  wifi_netif_connect_cancel(void);
wifi_connect_result_t wifi_netif_connect_wait(uint32_t timeout_ms);

/* Block until the interface has an address. 0 when it has, -1 on timeout or when a stop
 * ends the wait (errno EINTR; a stop that ends the app does not return). */
int wifi_netif_wait_ip(uint32_t timeout_ms);

/* Take the carrier down, which drops the lease (duneos_wifi_sta_disconnect). */
void wifi_netif_down(void);

/* Take the lwIP interface off the stack with the radio's driver (the registry entry
 * stays, down). Call after wifi_netif_down(). */
void wifi_netif_detach(void);
