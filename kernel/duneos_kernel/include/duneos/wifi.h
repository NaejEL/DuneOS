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

/* 1 once the driver is up (its start has finished, a stop has not begun), else 0. A plain read:
 * the exec overflow picks its heap floor from it. */
int duneos_wifi_radio_up(void);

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
 * Disconnect from the current AP and stop the WiFi radio (the radio keeps
 * running while a soft-AP is up).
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
 * Populate *info with the station's connection details (IP, GW, netmask, SSID,
 * RSSI). Returns 0 if connected with a valid IP, -1 if not connected: the
 * soft-AP's address is never reported here (see duneos_wifi_ap_status).
 */
int duneos_wifi_get_info(duneos_net_info_t *info);

/*
 * Block until the WiFi station interface has a valid IP address, or until
 * timeout_ms milliseconds have elapsed.  Pass 0 to wait indefinitely.  The
 * soft-AP's own address does not count: this answers "is there a route out".
 *
 * Returns 0 if an IP is (or becomes) available, -1 on timeout.
 *
 * Requires a network link (CONFIG_DUNEOS_NET: WiFi or Ethernet).
 */
int duneos_netif_wait_ip(uint32_t timeout_ms);

/*
 * Soft-AP: the board's own WiFi network. A phone joins it with no
 * infrastructure, gets an address by DHCP and talks to the app over sockets.
 * Every call returns 0 (or a count) or -errno; none sets errno.
 *
 * The AP is 192.168.4.1/24 and leases 192.168.4.2 to 192.168.4.9 to at most 4
 * stations. It offers no router and no DNS server, and it is never the default
 * route: the station interface keeps that. It has one owner, the app (pid)
 * that started it, and it stops when that app ends. Needs DUNEOS_PERM_NET.
 * Unsupported (-ENOTSUP) where the radio is a companion chip.
 */

/* duneos_wifi_ap_start() flag: an open network. Without it a PSK is required. */
#define DUNEOS_WIFI_AP_OPEN         0x1u

/* duneos_wifi_ap_start() flag: bring the link up and nothing else. The interface
 * "ap0" keeps whatever address and DHCP server a daemon configured on it (ioctl
 * SIOCSIFADDR, DUNEOS_SIOCSDHCPSTART), and the stop leaves them in place. Without
 * it the start applies 192.168.4.1/24 and a DHCP pool of .2 to .9, and the stop
 * removes them. */
#define DUNEOS_WIFI_AP_LINK_ONLY    0x2u

/*
 * duneos_wifi_ap_start() security request (ABI 21), three fields of `flags`. All zero
 * is what every earlier caller got: WPA2-PSK with the radio's default ciphers.
 * They apply to a secured AP only (-EINVAL with DUNEOS_WIFI_AP_OPEN).
 *
 * Key management (bits 4-6). WPA3-SAE needs the cipher CCMP (or GCMP) and PMF
 * required; the WPA2/SAE transition mode takes PMF capable.
 */
#define DUNEOS_WIFI_AP_KM_SHIFT     4
#define DUNEOS_WIFI_AP_KM_MASK      (0x7u << DUNEOS_WIFI_AP_KM_SHIFT)
#define DUNEOS_WIFI_AP_KM_WPA       (1u << DUNEOS_WIFI_AP_KM_SHIFT)   /* WPA-PSK (WPA1) */
#define DUNEOS_WIFI_AP_KM_WPA2      (2u << DUNEOS_WIFI_AP_KM_SHIFT)   /* WPA2-PSK */
#define DUNEOS_WIFI_AP_KM_WPA_WPA2  (3u << DUNEOS_WIFI_AP_KM_SHIFT)   /* WPA and WPA2 mixed */
#define DUNEOS_WIFI_AP_KM_SAE       (4u << DUNEOS_WIFI_AP_KM_SHIFT)   /* WPA3-SAE */
#define DUNEOS_WIFI_AP_KM_WPA2_SAE  (5u << DUNEOS_WIFI_AP_KM_SHIFT)   /* WPA2-PSK and SAE */

/* Pairwise cipher set (bits 8-10). */
#define DUNEOS_WIFI_AP_CIPHER_SHIFT     8
#define DUNEOS_WIFI_AP_CIPHER_MASK      (0x7u << DUNEOS_WIFI_AP_CIPHER_SHIFT)
#define DUNEOS_WIFI_AP_CIPHER_TKIP      (1u << DUNEOS_WIFI_AP_CIPHER_SHIFT)
#define DUNEOS_WIFI_AP_CIPHER_CCMP      (2u << DUNEOS_WIFI_AP_CIPHER_SHIFT)
#define DUNEOS_WIFI_AP_CIPHER_TKIP_CCMP (3u << DUNEOS_WIFI_AP_CIPHER_SHIFT)
#define DUNEOS_WIFI_AP_CIPHER_GCMP      (4u << DUNEOS_WIFI_AP_CIPHER_SHIFT)
#define DUNEOS_WIFI_AP_CIPHER_GCMP256   (5u << DUNEOS_WIFI_AP_CIPHER_SHIFT)

/* Protected management frames (bits 12-13). */
#define DUNEOS_WIFI_AP_PMF_SHIFT        12
#define DUNEOS_WIFI_AP_PMF_MASK         (0x3u << DUNEOS_WIFI_AP_PMF_SHIFT)
#define DUNEOS_WIFI_AP_PMF_CAPABLE      (1u << DUNEOS_WIFI_AP_PMF_SHIFT)
#define DUNEOS_WIFI_AP_PMF_REQUIRED     (2u << DUNEOS_WIFI_AP_PMF_SHIFT)

#define DUNEOS_WIFI_AP_SEC_MASK \
    (DUNEOS_WIFI_AP_KM_MASK | DUNEOS_WIFI_AP_CIPHER_MASK | DUNEOS_WIFI_AP_PMF_MASK)

#define DUNEOS_WIFI_AP_MAX_STATIONS 4

typedef struct {
    int32_t  owner_pid;      /* the app that started the AP */
    char     ssid[33];
    char     ip[16];         /* "192.168.4.1" */
    char     netmask[16];    /* "255.255.255.0" */
    uint8_t  up;
    uint8_t  open;           /* started with DUNEOS_WIFI_AP_OPEN */
    uint8_t  channel;        /* the channel in use now: a station association can move it */
    uint8_t  stations;       /* associated stations */
    uint8_t  key_mgmt;       /* the KM field of the request, shifted down: 0 for an open AP */
    uint8_t  cipher;         /* the CIPHER field, shifted down; the default set reads TKIP_CCMP */
    uint8_t  reserved;
} duneos_wifi_ap_status_t;

typedef struct {
    uint8_t mac[6];
    char    ip[16];          /* "" until the station has a lease */
} duneos_wifi_ap_client_t;

/*
 * Start the soft-AP and, unless DUNEOS_WIFI_AP_LINK_ONLY, its address and DHCP server. ssid is 1 to 32 bytes; psk is a WPA2
 * passphrase of 8 to 63 bytes, or NULL together with DUNEOS_WIFI_AP_OPEN; channel
 * is 0 (meaning 1) to 13. Initialises the WiFi subsystem first.
 *
 * -EINVAL: an argument out of range, a NULL psk without OPEN, a psk with OPEN, a
 * security field with OPEN, an impossible combination (TKIP with SAE, SAE without
 * PMF required, PMF required with the WPA2/SAE transition, GCMP with WPA).
 * -ENOTSUP also covers SAE and GCMP where the build or radio lacks them.
 * -EBUSY: an AP is already up. -EADDRINUSE: the station's address is inside
 * 192.168.4.0/24. -ENOMEM: too little internal RAM (one log line, sizes only).
 * -ENOTSUP: the radio cannot host an AP. -EIO: the radio refused.
 */
int duneos_wifi_ap_start(const char *ssid, const char *psk, int channel, unsigned flags);

/* Stop the AP and drop its stations. Not an error when it is down (0); -EPERM
 * from an app that is not its owner. */
int duneos_wifi_ap_stop(void);

/* Fill *out; up == 0 with the other fields zero when the AP is down. */
int duneos_wifi_ap_status(duneos_wifi_ap_status_t *out);

/* Fill out[0..max) with the associated stations, the leased address of each
 * ("" before a lease), and return how many were written. -EINVAL for a NULL
 * out or max <= 0; 0 while the AP is down. */
int duneos_wifi_ap_clients(duneos_wifi_ap_client_t *out, int max);
