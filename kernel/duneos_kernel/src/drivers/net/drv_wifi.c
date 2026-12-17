/*
 * DuneOS WiFi STA kernel helper — drv_wifi.c
 *
 * Provides duneos_wifi_* functions exported to userspace apps.
 * No /dev device node: this driver exposes pure-function ABI, not a file.
 *
 * Architecture:
 *   - duneos_wifi_init()      — lazy, idempotent; initialises NVS, the event
 *                               loop, the radio, lwIP's TCP/IP thread and the
 *                               STA interface (wifi_netif.c).
 *   - duneos_wifi_sta_connect() — associates via the hal_wifi control-plane
 *                               seam, then blocks until the interface holds a
 *                               DHCP address or the attempt times out.
 *   - The lwIP interface, its DHCP client and the IP-up bookkeeping live in
 *     wifi_netif.c; this file is the radio control plane and the public API.
 *
 * Phase 27 N3 (ADR 013): the kernel owns the WiFi struct netif. ESP-IDF's
 * netif wrapper is off the WiFi IP path: lwIP comes up with tcpip_init() here,
 * the interface sends and receives through hal_wifi_tx_packet() and
 * hal_wifi_set_rx_cb(), and DHCP is lwIP's own. The survey scan, esp_wifi_stop
 * and the SSID read stay on raw esp_wifi: the N1 seam does not cover them.
 */

#include "duneos/wifi.h"
#include "duneos/klog.h"
#include "duneos/osal.h"
#include "duneos/hal_wifi.h"

#include "wifi_netif.h"

#include "esp_wifi.h"
#include "esp_event.h"
#include "esp_heap_caps.h"
#include "nvs_flash.h"

#include "lwip/tcpip.h"
#ifdef CONFIG_LWIP_HOOK_TCP_ISN_DEFAULT
#include "esp_log.h"
#include "esp_random.h"
#include "lwip_default_hooks.h"
#endif

#include <stdlib.h>
#include <string.h>
#include <errno.h>

#define TAG "duneos/wifi"

static osal_spinlock_t    s_mux         = OSAL_SPINLOCK_INIT;
static bool               s_initialized = false;

static void tcpip_ready(void *arg)
{
    osal_sem_give((osal_sem_t)arg);
}

/* What esp_netif_init() used to do for us: seed the TCP initial sequence
 * numbers and start the TCP/IP thread, returning once it runs. */
static int lwip_start(void)
{
#ifdef CONFIG_LWIP_HOOK_TCP_ISN_DEFAULT
    uint8_t secret[16];
    esp_fill_random(secret, sizeof(secret));
    lwip_init_tcp_isn(esp_log_timestamp(), secret);
#endif
    osal_sem_t ready = osal_sem_create_binary();
    if (!ready) return -ENOMEM;
    tcpip_init(tcpip_ready, ready);
    int rc = osal_sem_take(ready, 5000);
    osal_sem_destroy(ready);
    return rc == 0 ? 0 : -ETIMEDOUT;
}

/* ------------------------------------------------------------------ */
/* Public API                                                          */
/* ------------------------------------------------------------------ */

/* WiFi+lwIP bring-up needs ~45 KiB of internal RAM, and the IDF radio
 * bring-up below ESP_ERROR_CHECKs some of its allocations — an OOM there is an
 * abort(), not an error return. This check runs first, ahead of the radio and
 * lwIP bring-up, so a daemon poking WiFi during the boot-time launch crunch
 * gets a clean -ENOMEM it can back off from, never takes the system down. */
#define WIFI_INIT_MIN_FREE_INTERNAL   (55 * 1024)
#define WIFI_INIT_MIN_LARGEST_BLOCK   (16 * 1024)

int duneos_wifi_init(void)
{
    osal_critical_enter(&s_mux);
    bool already = s_initialized;
    osal_critical_exit(&s_mux);
    if (already) return 0;

    size_t free_int = heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    size_t largest  = heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    if (free_int < WIFI_INIT_MIN_FREE_INTERNAL ||
        largest  < WIFI_INIT_MIN_LARGEST_BLOCK) {
        klog_w(TAG, "wifi init deferred: internal RAM tight (%zu free, %zu largest)",
               free_int, largest);
        errno = ENOMEM;
        return -1;
    }

    /* NVS: WiFi calibration data is stored here. */
    esp_err_t err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES ||
        err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        nvs_flash_erase();
        err = nvs_flash_init();
    }
    if (err != ESP_OK) {
        klog_e(TAG, "nvs_flash_init: %s", esp_err_to_name(err));
        return -1;
    }

    err = esp_event_loop_create_default();
    if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) {
        klog_e(TAG, "event loop: %s", esp_err_to_name(err));
        return -1;
    }

    wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
    err = esp_wifi_init(&cfg);
    if (err != ESP_OK) {
        klog_e(TAG, "esp_wifi_init: %s", esp_err_to_name(err));
        return -1;
    }

    esp_wifi_set_mode(WIFI_MODE_STA);

    uint8_t mac[6] = {0};
    if (esp_wifi_get_mac(WIFI_IF_STA, mac) == ESP_OK)
        snprintf(wifi_netif_info()->mac, sizeof(wifi_netif_info()->mac),
                 "%02x:%02x:%02x:%02x:%02x:%02x",
                 mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);

    /* Static, not s_initialized: a failure later in this function leaves init
     * incomplete, and the TCP/IP thread must not be started twice on the
     * retry (a second tcpip_init spawns a second thread). */
    static bool s_lwip_up = false;
    if (!s_lwip_up) {
        int rc = lwip_start();
        if (rc != 0) {
            klog_e(TAG, "lwip start: %d", rc);
            return -1;
        }
        s_lwip_up = true;
    }

    int rc = wifi_netif_attach(mac);
    if (rc != 0) {
        klog_e(TAG, "netif attach: %d", rc);
        return -1;
    }

    osal_critical_enter(&s_mux);
    s_initialized = true;
    osal_critical_exit(&s_mux);

    klog_i(TAG, "WiFi driver initialised");
    return 0;
}

int duneos_wifi_sta_connect(const char *ssid, const char *password,
                             uint32_t timeout_ms)
{
    if (!ssid || !password) { errno = EINVAL; return -1; }
    if (duneos_wifi_init() != 0) return -1;

    /* Arm the attempt and drain any stale signal as late as the bundled seam
     * call permits, so a DISCONNECTED left over from a prior aborted attempt
     * cannot fail this one. Genuine association events arrive after connect
     * (inside hal_wifi_connect_sta), so the attempt is armed before the call. */
    wifi_netif_connect_begin();

    int rc = hal_wifi_connect_sta(ssid, password);
    if (rc != 0) {
        wifi_netif_connect_abort();
        klog_e(TAG, "hal_wifi_connect_sta: %d", rc);
        hal_wifi_disconnect();
        return -1;
    }

    wifi_connect_result_t result = wifi_netif_connect_wait(timeout_ms);

    if (result == WIFI_CONNECT_OK) {
        /* Refresh SSID+RSSI now that we're confirmed connected. The SSID read
         * is not covered by the N1 seam, so this stays on raw esp_wifi. */
        duneos_net_info_t *info = wifi_netif_info();
        wifi_ap_record_t ap;
        if (esp_wifi_sta_get_ap_info(&ap) == ESP_OK) {
            strlcpy(info->ssid, (const char *)ap.ssid, sizeof(info->ssid));
            info->rssi = ap.rssi;
        }
        klog_i(TAG, "connected  ssid=%s  ip=%s  rssi=%d dBm",
               info->ssid, info->ip, (int)info->rssi);
        return 0;
    }

    if (result == WIFI_CONNECT_FAIL)
        klog_w(TAG, "connection refused by AP");
    else
        klog_w(TAG, "connect timeout (%lu ms)", (unsigned long)timeout_ms);

    /* Abort the in-flight attempt: without this a slow association can
     * complete after we reported failure, leaving the radio connected while
     * the caller believes it is down (every later retry then fails). */
    hal_wifi_disconnect();
    return -1;
}

int duneos_wifi_scan(duneos_wifi_ap_t *out, int max)
{
    if (!out || max <= 0) return -EINVAL;
    if (duneos_wifi_init() != 0) return -EIO;

    /* Bound the transient buffer: callers consume at most 16 records and a
     * dense RF environment can report 50+ APs — an unbounded buffer would
     * fragment the small no-PSRAM kernel heap. Extra headroom over max lets
     * the SSID dedup below still fill max unique entries. */
    enum { SCAN_CAP = 32 };
    hal_wifi_ap_info_t *recs = malloc(SCAN_CAP * sizeof(*recs));
    if (!recs) return -ENOMEM;

    int n = 0;
    int r = hal_wifi_scan(recs, SCAN_CAP, &n);
    if (r != 0) {
        free(recs);
        if (r == -EBUSY)  return -EBUSY;
        if (r == -ENOMEM) return -ENOMEM;
        klog_e(TAG, "hal_wifi_scan: %d", r);
        return -EIO;
    }
    if (n <= 0) {
        free(recs);
        return 0;
    }

    /* hal_wifi_scan already sorts by RSSI descending, so the first occurrence
     * of an SSID is its strongest: drop hidden SSIDs and later duplicates. */
    int count = 0;
    for (int i = 0; i < n && count < max; i++) {
        if (recs[i].ssid[0] == '\0') continue;
        bool dup = false;
        for (int j = 0; j < count; j++) {
            if (strcmp(out[j].ssid, recs[i].ssid) == 0) { dup = true; break; }
        }
        if (dup) continue;
        strlcpy(out[count].ssid, recs[i].ssid, sizeof(out[count].ssid));
        out[count].rssi     = recs[i].rssi;
        out[count].authmode = (uint8_t)recs[i].auth;
        out[count].channel  = recs[i].channel;
        count++;
    }

    free(recs);
    klog_i(TAG, "scan: %d found, %d returned", n, count);
    return count;
}

static duneos_wifi_auth_t map_auth(wifi_auth_mode_t m)
{
    switch (m) {
    case WIFI_AUTH_OPEN:                 return DUNEOS_WIFI_AUTH_OPEN;
    case WIFI_AUTH_WEP:                  return DUNEOS_WIFI_AUTH_WEP;
    case WIFI_AUTH_WPA_PSK:              return DUNEOS_WIFI_AUTH_WPA_PSK;
    case WIFI_AUTH_WPA2_PSK:             return DUNEOS_WIFI_AUTH_WPA2_PSK;
    case WIFI_AUTH_WPA_WPA2_PSK:         return DUNEOS_WIFI_AUTH_WPA_WPA2_PSK;
    case WIFI_AUTH_WPA3_PSK:             return DUNEOS_WIFI_AUTH_WPA3_PSK;
    case WIFI_AUTH_WPA2_WPA3_PSK:        return DUNEOS_WIFI_AUTH_WPA2_WPA3_PSK;
    case WIFI_AUTH_WPA2_ENTERPRISE:
    case WIFI_AUTH_WPA3_ENT_192:
    case WIFI_AUTH_WPA3_ENTERPRISE:
    case WIFI_AUTH_WPA2_WPA3_ENTERPRISE:
    case WIFI_AUTH_WPA_ENTERPRISE:       return DUNEOS_WIFI_AUTH_ENTERPRISE;
    case WIFI_AUTH_OWE:                  return DUNEOS_WIFI_AUTH_OWE;
    default:                             return DUNEOS_WIFI_AUTH_OTHER;
    }
}

static int cmp_ap_rssi_desc(const void *a, const void *b)
{
    const wifi_ap_record_t *ra = a, *rb = b;
    return (int)rb->rssi - (int)ra->rssi;
}

int duneos_wifi_survey(duneos_wifi_bss_t *out, int max, int passive)
{
    if (!out || max <= 0) return -EINVAL;
    if (duneos_wifi_init() != 0) return -EIO;

    /* Survey stays on raw esp_wifi: the N1 seam's hal_wifi_scan only does an
     * active NULL-config scan, and a passive/active scan-type parameter would
     * be unsanctioned N1-surface growth (SPEC decision Q2). */
    esp_err_t err = esp_wifi_start();
    if (err != ESP_OK) {
        klog_e(TAG, "esp_wifi_start: %s", esp_err_to_name(err));
        return -EIO;
    }

    /* Zeroed scan_time keeps ESP-IDF's per-channel defaults, which stay well
     * under the 1500 ms off-channel dwell that can drop an associated link. */
    wifi_scan_config_t cfg = {
        .show_hidden = true,
        .scan_type   = passive ? WIFI_SCAN_TYPE_PASSIVE : WIFI_SCAN_TYPE_ACTIVE,
    };
    err = esp_wifi_scan_start(&cfg, true);
    if (err == ESP_ERR_WIFI_STATE) return -EBUSY;
    if (err != ESP_OK) {
        klog_e(TAG, "survey scan_start: %s", esp_err_to_name(err));
        return -EIO;
    }

    uint16_t n = 0;
    esp_wifi_scan_get_ap_num(&n);
    if (n == 0) return 0;

    /* Same bound as duneos_wifi_scan: a dense RF environment reports 50+ APs
     * and the no-PSRAM kernel heap cannot take an unbounded transient list. */
    if (n > DUNEOS_WIFI_SURVEY_MAX) n = DUNEOS_WIFI_SURVEY_MAX;

    wifi_ap_record_t *recs = malloc((size_t)n * sizeof(*recs));
    if (!recs) {
        esp_wifi_clear_ap_list();
        return -ENOMEM;
    }

    err = esp_wifi_scan_get_ap_records(&n, recs);
    if (err != ESP_OK) {
        klog_e(TAG, "survey get_ap_records: %s", esp_err_to_name(err));
        free(recs);
        return -EIO;
    }

    qsort(recs, n, sizeof(*recs), cmp_ap_rssi_desc);

    int count = (n < (uint16_t)max) ? (int)n : max;
    for (int i = 0; i < count; i++) {
        memset(&out[i], 0, sizeof(out[i]));
        strlcpy(out[i].ssid, (const char *)recs[i].ssid, sizeof(out[i].ssid));
        memcpy(out[i].bssid, recs[i].bssid, sizeof(out[i].bssid));
        out[i].rssi    = recs[i].rssi;
        out[i].channel = recs[i].primary;
        out[i].auth    = map_auth(recs[i].authmode);
    }

    free(recs);
    klog_i(TAG, "survey (%s): %u found, %d returned",
           passive ? "passive" : "active", (unsigned)n, count);
    return count;
}

int duneos_wifi_sta_disconnect(void)
{
    if (!s_initialized) return 0;
    hal_wifi_disconnect();
    esp_wifi_stop();   /* not covered by the N1 seam — raw esp_wifi */
    wifi_netif_down();
    klog_i(TAG, "disconnected");
    return 0;
}

int duneos_wifi_get_info(duneos_net_info_t *info)
{
    if (!info) { errno = EINVAL; return -1; }
    duneos_net_info_t *cur = wifi_netif_info();
    if (!cur->ip[0]) return -1;

    *info = *cur;
    /* Refresh RSSI inline — cheap register read via the N1 seam. */
    int8_t rssi;
    if (hal_wifi_get_rssi(&rssi) == 0) {
        info->rssi = rssi;
        cur->rssi  = rssi;
    }
    return 0;
}

int duneos_netif_wait_ip(uint32_t timeout_ms)
{
    /* Fast path: already have an IP. */
    if (wifi_netif_info()->ip[0]) return 0;

    /* WiFi subsystem not yet initialised — caller must start a network daemon
     * before calling this function.  Return immediately rather than hanging. */
    if (!s_initialized) return -1;

    return wifi_netif_wait_ip(timeout_ms);
}
