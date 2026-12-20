/*
 * DuneOS WiFi STA kernel helper — drv_wifi.c
 *
 * Provides duneos_wifi_* functions exported to userspace apps.
 * No /dev device node: this driver exposes pure-function ABI, not a file.
 *
 * Architecture:
 *   - duneos_wifi_init()      — lazy, idempotent; brings the radio up through
 *                               hal_wifi_init, starts lwIP's TCP/IP thread
 *                               (netdev_stack_start) and registers the STA and,
 *                               where the radio can host one, the soft-AP link
 *                               with the netdev registry (wifi_netif.c,
 *                               wifi_ap_netif.c).
 *   - duneos_wifi_sta_connect() — associates via the hal_wifi control-plane
 *                               seam, then blocks until the interface holds a
 *                               DHCP address or the attempt times out.
 *   - The lwIP interfaces, their DHCP client and the default route belong to the
 *     netdev registry; the IP-up bookkeeping lives in wifi_netif.c; this file is
 *     the radio control plane and the public API.
 *
 * Phase 27 N3 (ADR 013): the kernel owns the WiFi struct netif. ESP-IDF's
 * netif wrapper is off the WiFi IP path: lwIP comes up with tcpip_init() here,
 * the interface sends and receives through hal_wifi_tx_packet() and
 * hal_wifi_set_rx_cb(), and DHCP is lwIP's own.
 *
 * OSAL-04: this file reaches the radio only through duneos/hal_wifi.h, memory
 * only through duneos/osal.h and lwIP only through netdev.h and wifi_netif.c,
 * so it compiles with no SDK present (tests/host/test_drv_wifi.c).
 */

#include "duneos/wifi.h"
#include "duneos/net_stack.h"
#include "duneos/klog.h"
#include "duneos/osal.h"
#include "duneos/hal_wifi.h"
#include "duneos/netdev.h"
#include "duneos/netmem.h"

#include "duneos/supervisor.h"

#include "wifi_ap_netif.h"
#include "wifi_netif.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>

#define TAG "duneos/wifi"

static osal_spinlock_t    s_mux         = OSAL_SPINLOCK_INIT;
static bool               s_initialized = false;

/* The soft-AP state machine. BUSY covers a start or a stop in progress, so two
 * callers never drive the radio at once and a reap can still tell the AP is not
 * down. Guarded by s_mux; the radio and lwIP calls run outside it. */
typedef enum { AP_DOWN = 0, AP_BUSY, AP_UP } ap_state_t;

static struct {
    ap_state_t state;
    int        owner;
    bool       open;
    uint8_t    channel;
    char       ssid[33];
    unsigned   reaped;
} s_ap;

/* True once the station side used the radio and until it is disconnected: the
 * soft-AP's teardown then leaves the radio running for it, otherwise stops it. */
static bool s_sta_wanted;

static void sta_wanted_set(bool v)
{
    osal_critical_enter(&s_mux);
    s_sta_wanted = v;
    osal_critical_exit(&s_mux);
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

    osal_mem_info_t mem;
    osal_mem_info(OSAL_MEM_INTERNAL, &mem);
    size_t free_int = mem.total_free;
    size_t largest  = mem.largest_free;
    if (free_int < WIFI_INIT_MIN_FREE_INTERNAL ||
        largest  < WIFI_INIT_MIN_LARGEST_BLOCK) {
        klog_w(TAG, "wifi init deferred: internal RAM tight (%zu free, %zu largest)",
               free_int, largest);
        errno = ENOMEM;
        return -1;
    }

    /* NVS, event loop, radio driver and mode: one bring-up in the backend. */
    hal_wifi_config_t hcfg = { .mode = HAL_WIFI_MODE_STA };
    netmem_mark_t step = netmem_begin();
    int hrc = hal_wifi_init(&hcfg);
    if (hrc != 0) {
        klog_e(TAG, "hal_wifi_init: %d", hrc);
        return -1;
    }
    netmem_end(NETMEM_STEP_DRIVER_INIT, "", step);

    uint8_t mac[6] = {0};
    if (hal_wifi_get_mac(mac) == 0)
        snprintf(wifi_netif_info()->mac, sizeof(wifi_netif_info()->mac),
                 "%02x:%02x:%02x:%02x:%02x:%02x",
                 mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);

    /* Idempotent: a failure later in this function leaves init incomplete, and
     * the TCP/IP thread must not be started twice on the retry. */
    step = netmem_begin();
    int rc = netdev_stack_start();
    if (rc != 0) {
        klog_e(TAG, "lwip start: %d", rc);
        return -1;
    }
    netmem_end(NETMEM_STEP_LWIP_START, "", step);

    step = netmem_begin();
    rc = wifi_netif_attach(mac);
    if (rc != 0) {
        klog_e(TAG, "netif attach: %d", rc);
        return -1;
    }
    netmem_end(NETMEM_STEP_STA_ATTACH, "wlan0", step);

    /* "ap0" is listed from here on, so a daemon can configure it before the AP
     * link comes up. A radio that cannot host an AP has none to list. */
    uint8_t ap_mac[6];
    if (hal_wifi_get_ap_mac(ap_mac) == 0 && wifi_ap_netif_register(ap_mac) != 0)
        klog_w(TAG, "ap0 not listed");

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
    sta_wanted_set(true);
    netmem_mark_t step = netmem_begin();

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
        netmem_end(NETMEM_STEP_STA_ASSOCIATED, "wlan0", step);
        /* Refresh SSID+RSSI now that we're confirmed connected. */
        duneos_net_info_t *info = wifi_netif_info();
        hal_wifi_ap_info_t ap;
        if (hal_wifi_get_ap_info(&ap) == 0) {
            strlcpy(info->ssid, ap.ssid, sizeof(info->ssid));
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
    sta_wanted_set(true);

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

static duneos_wifi_auth_t map_auth(hal_wifi_auth_t m)
{
    switch (m) {
    case HAL_WIFI_AUTH_OPEN:          return DUNEOS_WIFI_AUTH_OPEN;
    case HAL_WIFI_AUTH_WEP:           return DUNEOS_WIFI_AUTH_WEP;
    case HAL_WIFI_AUTH_WPA_PSK:       return DUNEOS_WIFI_AUTH_WPA_PSK;
    case HAL_WIFI_AUTH_WPA2_PSK:      return DUNEOS_WIFI_AUTH_WPA2_PSK;
    case HAL_WIFI_AUTH_WPA_WPA2_PSK:  return DUNEOS_WIFI_AUTH_WPA_WPA2_PSK;
    case HAL_WIFI_AUTH_WPA3_PSK:      return DUNEOS_WIFI_AUTH_WPA3_PSK;
    case HAL_WIFI_AUTH_WPA2_WPA3_PSK: return DUNEOS_WIFI_AUTH_WPA2_WPA3_PSK;
    case HAL_WIFI_AUTH_ENTERPRISE:    return DUNEOS_WIFI_AUTH_ENTERPRISE;
    case HAL_WIFI_AUTH_OWE:           return DUNEOS_WIFI_AUTH_OWE;
    default:                          return DUNEOS_WIFI_AUTH_OTHER;
    }
}

int duneos_wifi_survey(duneos_wifi_bss_t *out, int max, int passive)
{
    if (!out || max <= 0) return -EINVAL;
    if (duneos_wifi_init() != 0) return -EIO;
    sta_wanted_set(true);

    /* Same bound as duneos_wifi_scan: a dense RF environment reports 50+ APs
     * and the no-PSRAM kernel heap cannot take an unbounded transient list. */
    int want = max < DUNEOS_WIFI_SURVEY_MAX ? max : DUNEOS_WIFI_SURVEY_MAX;
    hal_wifi_ap_info_t *recs = malloc((size_t)want * sizeof(*recs));
    if (!recs) return -ENOMEM;

    int n = 0;
    int r = hal_wifi_survey(recs, (size_t)want, &n, passive != 0);
    if (r != 0) {
        free(recs);
        if (r == -EBUSY)  return -EBUSY;
        if (r == -ENOMEM) return -ENOMEM;
        klog_e(TAG, "hal_wifi_survey: %d", r);
        return -EIO;
    }

    for (int i = 0; i < n; i++) {
        memset(&out[i], 0, sizeof(out[i]));
        strlcpy(out[i].ssid, recs[i].ssid, sizeof(out[i].ssid));
        memcpy(out[i].bssid, recs[i].bssid, sizeof(out[i].bssid));
        out[i].rssi    = recs[i].rssi;
        out[i].channel = recs[i].channel;
        out[i].auth    = map_auth(recs[i].auth);
    }

    free(recs);
    klog_i(TAG, "survey (%s): %d returned", passive ? "passive" : "active", n);
    return n;
}

int duneos_wifi_sta_disconnect(void)
{
    if (!s_initialized) return 0;
    netmem_mark_t step = netmem_begin();
    hal_wifi_disconnect();
    osal_critical_enter(&s_mux);
    bool ap_alive = s_ap.state != AP_DOWN;
    s_sta_wanted = false;
    osal_critical_exit(&s_mux);
    if (!ap_alive) hal_wifi_stop();
    wifi_netif_down();
    netmem_end(NETMEM_STEP_STA_DISCONNECTED, "wlan0", step);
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

/* ------------------------------------------------------------------ */
/* Soft-AP (WIFI-AP-01)                                                */
/* ------------------------------------------------------------------ */

/* Internal RAM the AP needs on top of an initialised driver: the second
 * interface, the DHCP server and the radio's AP buffers. A provisional value:
 * it is to be resized from the board measurement of the AP's cost. */
#define WIFI_AP_MIN_FREE_INTERNAL   (16 * 1024)

#define AP_SSID_MAX  32
#define AP_PSK_MIN   8
#define AP_PSK_MAX   63
#define AP_CH_LIMIT 13

static void ap_state_set(ap_state_t st)
{
    osal_critical_enter(&s_mux);
    s_ap.state = st;
    if (st == AP_DOWN) {
        s_ap.owner   = 0;
        s_ap.ssid[0] = '\0';
    }
    osal_critical_exit(&s_mux);
}

/* Each step is safe to repeat, so a teardown also finishes a half-built AP. */
static void ap_teardown(void)
{
    netmem_mark_t step = netmem_begin();
    wifi_ap_netif_stop();
    hal_wifi_stop_ap();
    hal_wifi_set_mode(HAL_WIFI_MODE_STA);

    osal_critical_enter(&s_mux);
    bool sta = s_sta_wanted;
    osal_critical_exit(&s_mux);
    if (!sta) hal_wifi_stop();
    netmem_end(NETMEM_STEP_AP_DOWN, "ap0", step);
}

int duneos_wifi_ap_start(const char *ssid, const char *psk, int channel, unsigned flags)
{
    if (flags & ~(DUNEOS_WIFI_AP_OPEN | DUNEOS_WIFI_AP_LINK_ONLY)) return -EINVAL;
    bool open = (flags & DUNEOS_WIFI_AP_OPEN) != 0;
    bool link_only = (flags & DUNEOS_WIFI_AP_LINK_ONLY) != 0;

    size_t ssid_len = ssid ? strnlen(ssid, AP_SSID_MAX + 1) : 0;
    if (ssid_len < 1 || ssid_len > AP_SSID_MAX) return -EINVAL;
    if (channel < 0 || channel > AP_CH_LIMIT) return -EINVAL;
    if (open) {
        if (psk) return -EINVAL;
    } else {
        if (!psk) return -EINVAL;
        size_t n = strnlen(psk, AP_PSK_MAX + 1);
        if (n < AP_PSK_MIN || n > AP_PSK_MAX) return -EINVAL;
    }
    uint8_t ch = channel == 0 ? 1 : (uint8_t)channel;

    int me = duneos_getpid();
    osal_critical_enter(&s_mux);
    bool taken = s_ap.state != AP_DOWN;
    unsigned reaped_at = s_ap.reaped;
    if (!taken) {
        s_ap.state = AP_BUSY;
        s_ap.owner = me;
    }
    osal_critical_exit(&s_mux);
    if (taken) return -EBUSY;

    errno = 0;
    if (duneos_wifi_init() != 0) {
        int e = errno > 0 ? errno : EIO;
        ap_state_set(AP_DOWN);
        return -e;
    }

    osal_mem_info_t mem;
    osal_mem_info(OSAL_MEM_INTERNAL, &mem);
    if (mem.total_free < WIFI_AP_MIN_FREE_INTERNAL) {
        klog_w(TAG, "soft-AP refused: internal RAM tight (%zu free, %zu needed)",
               mem.total_free, (size_t)WIFI_AP_MIN_FREE_INTERNAL);
        ap_state_set(AP_DOWN);
        return -ENOMEM;
    }

    uint32_t sta_ip = wifi_netif_ipv4();
    if (!link_only && sta_ip && (sta_ip & WIFI_AP_NETMASK) == (WIFI_AP_IP & WIFI_AP_NETMASK)) {
        ap_state_set(AP_DOWN);
        return -EADDRINUSE;
    }

    uint8_t mac[6];
    netmem_mark_t step = netmem_begin();
    int rc = hal_wifi_set_mode(HAL_WIFI_MODE_APSTA);
    if (rc == 0) {
        rc = hal_wifi_start_ap(ssid, psk, ch);
        if (rc == 0) rc = hal_wifi_get_ap_mac(mac);
        if (rc == 0) netmem_end(NETMEM_STEP_AP_LINK_UP, "ap0", step);
        if (rc == 0) rc = wifi_ap_netif_start(mac, link_only);
        if (rc != 0) ap_teardown();
    }
    if (rc != 0) {
        klog_w(TAG, "soft-AP start failed: %d", rc);
        ap_state_set(AP_DOWN);
        return rc == -ENOTSUP || rc == -ENOMEM || rc == -EINVAL ? rc : -EIO;
    }

    osal_critical_enter(&s_mux);
    bool reaped = s_ap.reaped != reaped_at;
    if (!reaped) {
        s_ap.open    = open;
        s_ap.channel = ch;
        strlcpy(s_ap.ssid, ssid, sizeof(s_ap.ssid));
        s_ap.state   = AP_UP;
    }
    bool ours = s_ap.state == AP_DOWN || s_ap.owner == me;
    osal_critical_exit(&s_mux);

    if (reaped) {
        /* The owner was reaped while this start was still driving the radio: what
         * it built after the reap's teardown must not outlive it, unless another
         * app already took the AP over. */
        if (ours) {
            ap_teardown();
            ap_state_set(AP_DOWN);
        }
        return -ECANCELED;
    }

    klog_i(TAG, "soft-AP up: channel %d, %s", (int)ch, open ? "open" : "WPA2");
    return 0;
}

int duneos_wifi_ap_stop(void)
{
    int me = duneos_getpid();
    osal_critical_enter(&s_mux);
    ap_state_t st = s_ap.state;
    bool mine = s_ap.owner == me;
    if (st == AP_UP && mine) s_ap.state = AP_BUSY;
    osal_critical_exit(&s_mux);

    if (st == AP_DOWN) return 0;
    if (st == AP_BUSY) return -EBUSY;
    if (!mine) return -EPERM;

    ap_teardown();
    ap_state_set(AP_DOWN);
    klog_i(TAG, "soft-AP stopped");
    return 0;
}

void duneos_wifi_ap_reap(int pid)
{
    osal_critical_enter(&s_mux);
    bool mine = s_ap.state != AP_DOWN && s_ap.owner == pid;
    if (mine) {
        s_ap.state = AP_BUSY;
        s_ap.reaped++;
    }
    osal_critical_exit(&s_mux);
    if (!mine) return;

    ap_teardown();
    ap_state_set(AP_DOWN);
    klog_i(TAG, "soft-AP stopped with its app");
}

int duneos_wifi_ap_status(duneos_wifi_ap_status_t *out)
{
    if (!out) return -EINVAL;
    memset(out, 0, sizeof(*out));

    osal_critical_enter(&s_mux);
    bool up = s_ap.state == AP_UP;
    if (up) {
        out->owner_pid = s_ap.owner;
        out->open      = s_ap.open;
        out->channel   = s_ap.channel;
        strlcpy(out->ssid, s_ap.ssid, sizeof(out->ssid));
    }
    osal_critical_exit(&s_mux);
    if (!up) return 0;

    out->up = 1;
    wifi_ap_netif_address(out->ip, out->netmask);

    uint8_t live;
    if (hal_wifi_get_ap_channel(&live) == 0) out->channel = live;

    uint8_t macs[DUNEOS_WIFI_AP_MAX_STATIONS][6];
    int n = hal_wifi_ap_stations(macs, DUNEOS_WIFI_AP_MAX_STATIONS);
    out->stations = n > 0 ? (uint8_t)n : 0;
    return 0;
}

int duneos_wifi_ap_clients(duneos_wifi_ap_client_t *out, int max)
{
    if (!out || max <= 0) return -EINVAL;

    osal_critical_enter(&s_mux);
    bool up = s_ap.state == AP_UP;
    osal_critical_exit(&s_mux);
    if (!up) return 0;

    if (max > DUNEOS_WIFI_AP_MAX_STATIONS) max = DUNEOS_WIFI_AP_MAX_STATIONS;
    uint8_t macs[DUNEOS_WIFI_AP_MAX_STATIONS][6];
    int n = hal_wifi_ap_stations(macs, max);
    if (n <= 0) return 0;

    for (int i = 0; i < n; i++) {
        memcpy(out[i].mac, macs[i], sizeof(out[i].mac));
        wifi_ap_netif_lease(macs[i], out[i].ip);
    }
    return n;
}
