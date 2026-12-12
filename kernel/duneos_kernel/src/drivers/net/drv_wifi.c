/*
 * DuneOS WiFi STA kernel helper — drv_wifi.c
 *
 * Provides duneos_wifi_* functions exported to userspace apps.
 * No /dev device node: this driver exposes pure-function ABI, not a file.
 *
 * Architecture:
 *   - duneos_wifi_init()      — lazy, idempotent; brings up NVS, the radio
 *                               (via raw esp_wifi for the SDK prefix), lwIP's
 *                               TCP/IP thread, and registers the STA lwIP
 *                               interface this driver owns.
 *   - duneos_wifi_sta_connect() — associates via the hal_wifi control-plane
 *                               seam, then blocks on an OSAL semaphore until
 *                               the interface acquires a DHCP address or the
 *                               attempt times out.
 *   - Control-plane events (associate / disassociate) arrive via the hal_wifi
 *     event callback; the lwIP interface-up / DHCP transitions are detected
 *     through lwIP's extended netif callback, which runs on the TCP/IP thread.
 *   - An OSAL spinlock guards s_initialized, s_connecting, s_connect_result
 *     and s_have_ip against concurrent calls from different app slots.
 *
 * Phase 27 N3 (ADR 013): this driver owns the WiFi lwIP `struct netif`
 * directly. The ESP-IDF netif wrapper is off the WiFi IP path — lwIP is brought
 * up with tcpip_init(), the interface is registered with netif_add()/
 * tcpip_input, its link-layer output calls hal_wifi_tx_packet() (N1 seam) and
 * its RX feed is registered via hal_wifi_set_rx_cb(). DHCP is driven through
 * lwIP (dhcp_start). All lwIP state mutations from non-TCP/IP threads go
 * through the thread-safe netifapi_* wrappers (core-locking is off).
 */

#include "duneos/wifi.h"
#include "duneos/klog.h"
#include "duneos/osal.h"
#include "duneos/hal_wifi.h"

#include "esp_wifi.h"
#include "esp_event.h"
#include "esp_heap_caps.h"
#include "nvs_flash.h"

#include "lwip/tcpip.h"
#include "lwip/netif.h"
#include "lwip/netifapi.h"
#include "lwip/dhcp.h"
#include "lwip/etharp.h"
#include "lwip/pbuf.h"
#include "lwip/ip_addr.h"
#include "lwip/ip4_addr.h"
#include "lwip/err.h"

#include <stdlib.h>
#include <string.h>
#include <errno.h>

#define TAG "duneos/wifi"

typedef enum {
    CONNECT_NONE = 0,   /* no outcome yet for the in-flight attempt */
    CONNECT_OK,         /* got an IP while connecting                */
    CONNECT_FAIL,       /* DISCONNECTED arrived while connecting     */
} connect_result_t;

static osal_spinlock_t    s_mux            = OSAL_SPINLOCK_INIT;
static bool               s_initialized    = false;
static bool               s_connecting     = false;
static connect_result_t   s_connect_result = CONNECT_NONE;
static bool               s_have_ip        = false;   /* level-triggered IP flag */
static osal_sem_t         s_connect_sem    = NULL;    /* per-connect-attempt signal */
static osal_sem_t         s_netif_sem      = NULL;    /* wakes duneos_netif_wait_ip */
static duneos_net_info_t  s_info;   /* zero-initialised at BSS */

/* The WiFi STA interface this driver owns. Static storage, never a boot-path
 * stack local (LEG-37). */
static struct netif       s_wlan_netif;
static uint8_t            s_hwaddr[6];
NETIF_DECLARE_EXT_CALLBACK(s_ext_cb)

/* ------------------------------------------------------------------ */
/* lwIP data path (runs on the TCP/IP thread / WiFi RX task)          */
/* ------------------------------------------------------------------ */

static err_t wlan_linkoutput(struct netif *nif, struct pbuf *p)
{
    (void)nif;
    int rc;
    if (p->len == p->tot_len) {
        rc = hal_wifi_tx_packet((const uint8_t *)p->payload, p->tot_len);
    } else {
        /* Chained pbuf (typical for a TCP segment: header + data). hal_wifi
         * copies into the radio's TX buffer, so hand it one contiguous span. */
        struct pbuf *q = pbuf_clone(PBUF_RAW, PBUF_RAM, p);
        if (!q) return ERR_MEM;
        rc = hal_wifi_tx_packet((const uint8_t *)q->payload, q->tot_len);
        pbuf_free(q);
    }
    return (rc == 0) ? ERR_OK : ERR_IF;
}

static void wlan_rx_cb(const uint8_t *data, size_t len, void *ctx)
{
    (void)ctx;
    struct netif *nif = &s_wlan_netif;
    struct pbuf *p = pbuf_alloc(PBUF_RAW, (u16_t)len, PBUF_POOL);
    if (!p) return;
    if (pbuf_take(p, data, (u16_t)len) != ERR_OK) {
        pbuf_free(p);
        return;
    }
    /* netif->input is tcpip_input (set at netif_add): a thread-safe handoff
     * that posts the frame to the TCP/IP thread for ethernet_input. */
    if (nif->input(p, nif) != ERR_OK) pbuf_free(p);
}

static err_t wlan_netif_init(struct netif *nif)
{
    nif->name[0] = 'w';
    nif->name[1] = 'l';
    nif->output     = etharp_output;
    nif->linkoutput = wlan_linkoutput;
    nif->mtu        = 1500;
    nif->hwaddr_len = 6;
    memcpy(nif->hwaddr, s_hwaddr, sizeof(s_hwaddr));
    nif->flags = NETIF_FLAG_BROADCAST | NETIF_FLAG_ETHARP | NETIF_FLAG_IGMP;
    return ERR_OK;
}

/* ------------------------------------------------------------------ */
/* Interface-up detection (lwIP extended callback, TCP/IP thread)     */
/* ------------------------------------------------------------------ */

static void wlan_ext_cb(struct netif *nif, netif_nsc_reason_t reason,
                        const netif_ext_callback_args_t *args)
{
    (void)args;
    if (nif != &s_wlan_netif) return;
    if (!(reason & (LWIP_NSC_IPV4_ADDRESS_CHANGED | LWIP_NSC_STATUS_CHANGED |
                    LWIP_NSC_LINK_CHANGED | LWIP_NSC_NETIF_REMOVED))) {
        return;
    }

    bool up = netif_is_up(nif) && !ip4_addr_isany_val(*netif_ip4_addr(nif));

    if (up) {
        ip4addr_ntoa_r(netif_ip4_addr(nif),    s_info.ip,      sizeof(s_info.ip));
        ip4addr_ntoa_r(netif_ip4_gw(nif),      s_info.gw,      sizeof(s_info.gw));
        ip4addr_ntoa_r(netif_ip4_netmask(nif), s_info.netmask, sizeof(s_info.netmask));
    } else {
        s_info.ip[0]      = '\0';
        s_info.gw[0]      = '\0';
        s_info.netmask[0] = '\0';
    }

    bool signal_ok = false;
    osal_critical_enter(&s_mux);
    s_have_ip = up;
    if (up && s_connecting && s_connect_result == CONNECT_NONE) {
        s_connect_result = CONNECT_OK;
        signal_ok = true;
    }
    osal_critical_exit(&s_mux);

    if (up) {
        /* Level-triggered: s_have_ip is the source of truth, the semaphore is
         * only the wakeup for duneos_netif_wait_ip() callers. */
        if (s_netif_sem) osal_sem_give(s_netif_sem);
        if (signal_ok)   osal_sem_give(s_connect_sem);
    } else {
        /* IP is gone: drop any pending netif wake so a later waiter blocks. */
        if (s_netif_sem) osal_sem_take(s_netif_sem, 0);
    }
}

/* ------------------------------------------------------------------ */
/* Control-plane event callback (hal_wifi event task)                  */
/* ------------------------------------------------------------------ */

static void on_wifi_event(int event, void *ctx)
{
    (void)ctx;

    if (event == HAL_WIFI_EVENT_STA_CONNECTED) {
        /* Associated: bring the lwIP link up and start DHCP. netifapi_*
         * marshals to the TCP/IP thread (lwIP core-locking is off). */
        netifapi_netif_set_link_up(&s_wlan_netif);
        netifapi_dhcp_start(&s_wlan_netif);
        return;
    }

    if (event != HAL_WIFI_EVENT_STA_DISCONNECTED) return;

    s_info.ssid[0] = '\0';
    s_info.rssi    = 0;

    bool signal_fail = false;
    osal_critical_enter(&s_mux);
    s_have_ip = false;
    if (s_connecting && s_connect_result == CONNECT_NONE) {
        s_connect_result = CONNECT_FAIL;
        signal_fail = true;
    }
    osal_critical_exit(&s_mux);

    netifapi_dhcp_stop(&s_wlan_netif);
    netifapi_netif_set_link_down(&s_wlan_netif);

    /* IP is gone: drop any pending netif wake so a later waiter blocks. */
    if (s_netif_sem) osal_sem_take(s_netif_sem, 0);
    if (signal_fail) osal_sem_give(s_connect_sem);
}

/* ------------------------------------------------------------------ */
/* Public API                                                          */
/* ------------------------------------------------------------------ */

/* WiFi+lwIP bring-up needs ~45 KiB of internal RAM, and parts of the IDF
 * radio bring-up ESP_ERROR_CHECK their allocations — an OOM there is an
 * abort(), not an error return. This watermark MUST run first, ahead of any
 * tcpip_init / netif_add / radio bring-up, so a daemon poking WiFi during the
 * boot-time launch crunch gets a clean -ENOMEM it can back off from instead of
 * taking the system down. */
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

    if (esp_wifi_get_mac(WIFI_IF_STA, s_hwaddr) == ESP_OK)
        snprintf(s_info.mac, sizeof(s_info.mac),
                 "%02x:%02x:%02x:%02x:%02x:%02x",
                 s_hwaddr[0], s_hwaddr[1], s_hwaddr[2],
                 s_hwaddr[3], s_hwaddr[4], s_hwaddr[5]);

    /* Static, not s_initialized: a failure later in this function leaves init
     * incomplete, and the TCP/IP thread + interface must not be created twice
     * on the retry (a second tcpip_init spawns a second thread; a second
     * netif_add re-registers the one-shot extended callback). */
    static bool s_lwip_up = false;
    if (!s_lwip_up) {
        tcpip_init(NULL, NULL);
        /* The init callback (wlan_netif_init) and ext callback run on the
         * TCP/IP thread; netifapi_* marshals these setup calls there. */
        if (netifapi_netif_add(&s_wlan_netif, IP4_ADDR_ANY4, IP4_ADDR_ANY4,
                               IP4_ADDR_ANY4, NULL, wlan_netif_init,
                               tcpip_input) != ERR_OK) {
            klog_e(TAG, "netif_add failed");
            return -1;
        }
        netif_add_ext_callback(&s_ext_cb, wlan_ext_cb);
        netifapi_netif_set_default(&s_wlan_netif);
        netifapi_netif_set_up(&s_wlan_netif);
        s_lwip_up = true;
    }

    hal_wifi_set_rx_cb(wlan_rx_cb, NULL);
    hal_wifi_set_event_cb(on_wifi_event, NULL);

    if (!s_connect_sem) {
        s_connect_sem = osal_sem_create_binary();
        if (!s_connect_sem) {
            klog_e(TAG, "connect sem create failed");
            return -1;
        }
    }
    if (!s_netif_sem) {
        s_netif_sem = osal_sem_create_binary();
        if (!s_netif_sem) {
            klog_e(TAG, "netif sem create failed");
            return -1;
        }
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
     * (inside hal_wifi_connect_sta), so s_connecting is set before the call. */
    osal_critical_enter(&s_mux);
    s_connecting = true;
    s_connect_result = CONNECT_NONE;
    osal_critical_exit(&s_mux);
    osal_sem_take(s_connect_sem, 0);

    int rc = hal_wifi_connect_sta(ssid, password);
    if (rc != 0) {
        osal_critical_enter(&s_mux);
        s_connecting = false;
        osal_critical_exit(&s_mux);
        klog_e(TAG, "hal_wifi_connect_sta: %d", rc);
        hal_wifi_disconnect();
        return -1;
    }

    uint32_t to = (timeout_ms == 0) ? OSAL_WAIT_FOREVER : timeout_ms;
    osal_sem_take(s_connect_sem, to);

    connect_result_t result;
    osal_critical_enter(&s_mux);
    s_connecting = false;
    result = s_connect_result;
    osal_critical_exit(&s_mux);

    if (result == CONNECT_OK) {
        /* Refresh SSID+RSSI now that we're confirmed connected. The SSID read
         * is not covered by the N1 seam, so this stays on raw esp_wifi. */
        wifi_ap_record_t ap;
        if (esp_wifi_sta_get_ap_info(&ap) == ESP_OK) {
            strlcpy(s_info.ssid, (const char *)ap.ssid, sizeof(s_info.ssid));
            s_info.rssi = ap.rssi;
        }
        klog_i(TAG, "connected  ssid=%s  ip=%s  rssi=%d dBm",
               s_info.ssid, s_info.ip, (int)s_info.rssi);
        return 0;
    }

    if (result == CONNECT_FAIL)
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

    /* Bring the lwIP side down explicitly: a plain esp_wifi_stop() does not
     * always emit a STA_DISCONNECTED event, and a stale DHCP lease on a
     * link-down interface would leave duneos_wifi_get_info() reporting a dead
     * address. netifapi_* is idempotent, so the async event path can repeat it. */
    netifapi_dhcp_stop(&s_wlan_netif);
    netifapi_netif_set_link_down(&s_wlan_netif);

    osal_critical_enter(&s_mux);
    s_have_ip = false;
    osal_critical_exit(&s_mux);
    if (s_netif_sem) osal_sem_take(s_netif_sem, 0);

    memset(&s_info, 0, sizeof(s_info));
    klog_i(TAG, "disconnected");
    return 0;
}

int duneos_wifi_get_info(duneos_net_info_t *info)
{
    if (!info) { errno = EINVAL; return -1; }
    if (!s_info.ip[0]) return -1;

    *info = s_info;
    /* Refresh RSSI inline — cheap register read via the N1 seam. */
    int8_t rssi;
    if (hal_wifi_get_rssi(&rssi) == 0) {
        info->rssi  = rssi;
        s_info.rssi = rssi;
    }
    return 0;
}

int duneos_netif_wait_ip(uint32_t timeout_ms)
{
    /* Fast path: already have an IP. */
    if (s_info.ip[0]) return 0;

    /* WiFi subsystem not yet initialised — caller must start a network daemon
     * before calling this function.  Return immediately rather than hanging. */
    if (!s_initialized || !s_netif_sem) return -1;

    /* Level-triggered: if the IP is already up, return at once. A plain binary
     * semaphore would be edge-triggered and hang a late waiter; s_have_ip is
     * the real state and the semaphore is only the blocking wakeup. */
    bool up;
    osal_critical_enter(&s_mux);
    up = s_have_ip;
    osal_critical_exit(&s_mux);
    if (up) return 0;

    uint32_t to = (timeout_ms == 0) ? OSAL_WAIT_FOREVER : timeout_ms;
    if (osal_sem_take(s_netif_sem, to) != 0) return -1;

    osal_critical_enter(&s_mux);
    up = s_have_ip;
    osal_critical_exit(&s_mux);
    if (up) {
        /* Cascade the wake so every waiter that blocked before IP-up releases;
         * a leftover token is drained on the next DISCONNECTED. */
        osal_sem_give(s_netif_sem);
        return 0;
    }
    return -1;
}
