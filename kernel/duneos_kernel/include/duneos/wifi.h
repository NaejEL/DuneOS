#pragma once
#include <stdint.h>
#include "duneos/net.h"   /* duneos_net_info_t (shared with Ethernet) */

/*
 * DuneOS WiFi STA API — callable by apps via the kernel symbol table.
 *
 * All ESP-IDF / FreeRTOS complexity is hidden inside drv_wifi.c.
 * Apps include only this header; no ESP-IDF headers required.
 *
 * Only available when CONFIG_DUNEOS_DRV_WIFI=y in the board's
 * sdkconfig.defaults. On boards without WiFi support the symbols simply
 * do not appear in the kernel export table and apps that request them
 * will fail to load.
 */

/*
 * Initialise the WiFi subsystem: NVS, netif, default event loop, WiFi driver.
 * Idempotent — safe (and cheap) to call multiple times.
 * Returns 0 on success, -1 on error.
 */
int duneos_wifi_init(void);

/*
 * Connect to an AP in STA mode.
 * Blocks until an IP address is assigned, or until timeout_ms milliseconds
 * have elapsed.  Pass 0 for timeout_ms to wait indefinitely.
 * Returns 0 on success (IP acquired), -1 on timeout or connection error.
 *
 * It is safe to call duneos_wifi_sta_connect() again after a failure or
 * disconnect — it will attempt to reconnect with the new credentials.
 */
int duneos_wifi_sta_connect(const char *ssid, const char *password,
                             uint32_t timeout_ms);

/*
 * Disconnect from the current AP and stop the WiFi radio.
 * Returns 0 on success.
 */
int duneos_wifi_sta_disconnect(void);

typedef struct {
    char    ssid[33];    /* NUL-terminated */
    int8_t  rssi;        /* dBm */
    uint8_t authmode;    /* 0 = open, nonzero = secured (esp wifi_auth_mode_t value) */
    uint8_t channel;
} duneos_wifi_ap_t;

/*
 * Blocking scan (~2 s).  Fills out[] with up to max records, deduplicated
 * by SSID (keeping the strongest RSSI), sorted by RSSI descending; hidden
 * SSIDs are skipped.
 *
 * Calls duneos_wifi_init() internally; works whether or not the STA is
 * associated.
 *
 * Returns the number of APs written (>= 0) or -errno.
 * -EBUSY if a connect attempt is in flight.
 */
int duneos_wifi_scan(duneos_wifi_ap_t *out, int max);

/* Auth mode of a survey record. Owned by DuneOS so userspace never depends on
 * the ESP-IDF numbering, which moves between releases. */
typedef enum {
    DUNEOS_WIFI_AUTH_OPEN = 0,
    DUNEOS_WIFI_AUTH_WEP,
    DUNEOS_WIFI_AUTH_WPA_PSK,
    DUNEOS_WIFI_AUTH_WPA2_PSK,
    DUNEOS_WIFI_AUTH_WPA_WPA2_PSK,
    DUNEOS_WIFI_AUTH_WPA3_PSK,
    DUNEOS_WIFI_AUTH_WPA2_WPA3_PSK,
    DUNEOS_WIFI_AUTH_ENTERPRISE,
    DUNEOS_WIFI_AUTH_OWE,
    DUNEOS_WIFI_AUTH_OTHER,       /* anything not named above */
    DUNEOS_WIFI_AUTH_COUNT
} duneos_wifi_auth_t;

#define DUNEOS_WIFI_SURVEY_MAX 32

typedef struct {
    char               ssid[33];   /* NUL-terminated; "" for a hidden SSID */
    uint8_t            bssid[6];
    int8_t             rssi;       /* dBm */
    uint8_t            channel;    /* primary channel */
    duneos_wifi_auth_t auth;
} duneos_wifi_bss_t;

/*
 * Blocking full scan for analysers. Unlike duneos_wifi_scan(): one record per
 * BSSID with no SSID dedup, hidden SSIDs included, sorted by RSSI descending,
 * at most DUNEOS_WIFI_SURVEY_MAX records. passive != 0 selects a passive scan
 * (listen only, ~5 s for 13 channels); 0 an active one.
 *
 * Calls duneos_wifi_init() internally; works whether or not the STA is
 * associated.
 *
 * Returns the number of records written (>= 0) or -errno.
 * -EINVAL for a NULL buffer or max <= 0, -EBUSY if a connect is in flight.
 */
int duneos_wifi_survey(duneos_wifi_bss_t *out, int max, int passive);

/*
 * Populate *info with current connection details (IP, GW, netmask, SSID, RSSI).
 * Returns 0 if connected with a valid IP, -1 if not connected.
 */
int duneos_wifi_get_info(duneos_net_info_t *info);

/*
 * Block until any network interface has a valid IP address, or until
 * timeout_ms milliseconds have elapsed.  Pass 0 to wait indefinitely.
 *
 * Transport-agnostic: fires on WiFi STA, WiFi AP, Ethernet — whatever
 * interface received an IP event first.  Intended for apps that want to
 * wait for "network up" without knowing or caring which daemon connected.
 *
 * Returns 0 if an IP is (or becomes) available, -1 on timeout.
 *
 * Requires CONFIG_DUNEOS_DRV_WIFI=y (the only network driver today).
 * When an Ethernet driver is added it will share the same event group.
 */
int duneos_netif_wait_ip(uint32_t timeout_ms);
