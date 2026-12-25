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
 * Teardown: a process holds the radio from its first WiFi call until it ends, an
 * open /dev/raw80211 until it is closed, and an administratively up interface
 * keeps its users' hold meaningful. When none is left (or both interfaces are
 * administratively down), the driver is released through hal_wifi_deinit(); the
 * next call brings it back. hal_wifi_deinit() also gives back the NVS handle and
 * the default event loop its init started; lwIP's TCP/IP thread stays.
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

#include "duneos/section.h"
#include "duneos/supervisor.h"

#include "wifi_ap_auth.h"
#include "wifi_ap_netif.h"
#include "wifi_netif.h"

#if __has_include("board_config.h")
#include "board_config.h"
#endif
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
    uint8_t    key_mgmt;
    uint8_t    cipher;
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

/* Who needs the radio. Guarded by s_mux. A holder is a pid with the kinds of use it
 * made; a kernel task (no pid) pins the radio for good. A full table pins it too
 * rather than lose a holder. */
#define HOLD_STA     0x1
#define HOLD_AP      0x2
#define HOLDERS_MAX  8

static struct {
    int     pid;
    uint8_t kinds;
} s_hold[HOLDERS_MAX];
static bool     s_pinned;
static unsigned s_raw_open;
static bool     s_sta_admin_down, s_ap_admin_down;

/* A teardown in progress refuses new entries; s_inflight counts the calls inside the
 * radio (a connect, a scan) so the driver is not released under them. s_gen tells a
 * call that began before a teardown from the ones after it: a task the supervisor
 * deleted inside the radio never leaves, and its count must not outlive it. */
static bool     s_tearing;
static unsigned s_inflight, s_gen;

/* Longer than a passive survey (13 channels of about 360 ms), the longest call that
 * can be inside the radio when the last holder goes. */
#define TEARDOWN_DRAIN_MS  6000
#define TEARDOWN_POLL_MS   10
/* esp_wifi_stop + esp_wifi_deinit + the netif detach, measured at about a second. */
#define TEARDOWN_RELEASE_MS 1500

_Static_assert(DUNEOS_STOP_DEFER_MAX_MS >= TEARDOWN_RELEASE_MS + 2 * DUNEOS_STOP_GRACE_MS,
               "a forced stop must not land inside the radio release: widen the stop deferral");

static void holder_mark_locked(int pid, uint8_t kind)
{
    if (pid <= 0) {
        s_pinned = true;
    } else {
        int free_i = -1, at = -1;
        for (int i = 0; i < HOLDERS_MAX; i++) {
            if (s_hold[i].pid == pid) at = i;
            else if (s_hold[i].pid == 0 && free_i < 0) free_i = i;
        }
        if (at >= 0) s_hold[at].kinds |= kind;
        else if (free_i >= 0) { s_hold[free_i].pid = pid; s_hold[free_i].kinds = kind; }
        else s_pinned = true;
    }
}

static void holder_mark(uint8_t kind)
{
    int pid = duneos_getpid();
    osal_critical_enter(&s_mux);
    holder_mark_locked(pid, kind);
    osal_critical_exit(&s_mux);
}

static void holder_unmark(int pid, uint8_t kind)
{
    osal_critical_enter(&s_mux);
    for (int i = 0; pid > 0 && i < HOLDERS_MAX; i++) {
        if (s_hold[i].pid != pid) continue;
        s_hold[i].kinds &= (uint8_t)~kind;
        if (s_hold[i].kinds == 0) s_hold[i].pid = 0;
    }
    osal_critical_exit(&s_mux);
}

static bool holder_remove(int pid)
{
    bool found = false;
    osal_critical_enter(&s_mux);
    for (int i = 0; i < HOLDERS_MAX; i++) {
        if (pid > 0 && s_hold[i].pid == pid) {
            s_hold[i].pid = 0;
            s_hold[i].kinds = 0;
            found = true;
        }
    }
    osal_critical_exit(&s_mux);
    return found;
}

static bool radio_needed_locked(void)
{
    if (s_raw_open > 0 || s_ap.state != AP_DOWN || s_pinned) return true;
    for (int i = 0; i < HOLDERS_MAX; i++) {
        if (s_hold[i].pid == 0) continue;
        if ((s_hold[i].kinds & HOLD_STA) && !s_sta_admin_down) return true;
        if ((s_hold[i].kinds & HOLD_AP) && !s_ap_admin_down) return true;
    }
    return false;
}

static bool radio_enter(unsigned *gen)
{
    osal_critical_enter(&s_mux);
    bool ok = s_initialized && !s_tearing;
    if (ok) {
        s_inflight++;
        *gen = s_gen;
    }
    osal_critical_exit(&s_mux);
    return ok;
}

static void radio_leave(unsigned gen)
{
    osal_critical_enter(&s_mux);
    if (gen == s_gen && s_inflight > 0) s_inflight--;
    osal_critical_exit(&s_mux);
}

static bool radio_usable(void)
{
    osal_critical_enter(&s_mux);
    bool ok = s_initialized && !s_tearing;
    osal_critical_exit(&s_mux);
    return ok;
}

static bool sta_admin_is_down(void)
{
    osal_critical_enter(&s_mux);
    bool down = s_sta_admin_down;
    osal_critical_exit(&s_mux);
    return down;
}

static void ap_teardown(void);
static void radio_teardown(void);

static void radio_release_if_idle(void)
{
    osal_critical_enter(&s_mux);
    bool idle = s_initialized && !s_tearing && !radio_needed_locked();
    osal_critical_exit(&s_mux);
    if (idle) radio_teardown();
}

/* ------------------------------------------------------------------ */
/* Public API                                                          */
/* ------------------------------------------------------------------ */

/* The free-RAM floor is a per-board figure: board.yaml `wifi_min_free_internal`, which bspgen
 * writes into board_config.h as the macro tested below. The CardPuter declares 44144 B, its
 * measured first driver init (31936 B) plus the lwIP start (4016 B) plus 8 KiB of margin
 * (boards/m5stack-cardputer/ram_budget.yaml `reclaim.wifi_preflight_watermark` has the
 * derivation, tools/dbt/tests/test_net_ram_reclaim.py checks it). A board with no measured figure
 * keeps 56320 B: a lower number with no measurement could let ESP-IDF reach an abort mid-init. The
 * largest-block threshold is not yet re-derived and keeps its value.
 * WiFi+lwIP bring-up needs internal RAM, and the IDF radio
 * bring-up below ESP_ERROR_CHECKs some of its allocations — an OOM there is an
 * abort(), not an error return. This check runs first, ahead of the radio and
 * lwIP bring-up, so a daemon poking WiFi during the boot-time launch crunch
 * gets a clean -ENOMEM it can back off from, never takes the system down. */
#define WIFI_INIT_MIN_FREE_INTERNAL_DEFAULT   56320
#define WIFI_INIT_MIN_LARGEST_BLOCK           (16 * 1024)

#ifdef DUNEOS_WIFI_MIN_FREE_INTERNAL
#define WIFI_PREFLIGHT_FREE   DUNEOS_WIFI_MIN_FREE_INTERNAL
#else
#define WIFI_PREFLIGHT_FREE   WIFI_INIT_MIN_FREE_INTERNAL_DEFAULT
#endif

/* The largest-block threshold is per board too: board.yaml `wifi_min_largest_block`, written by
 * bspgen as the macro tested below. A board that has not measured its largest single bring-up
 * allocation keeps the 16 KiB default. */
#ifdef DUNEOS_WIFI_MIN_LARGEST_BLOCK
#define WIFI_PREFLIGHT_LARGEST   DUNEOS_WIFI_MIN_LARGEST_BLOCK
#else
#define WIFI_PREFLIGHT_LARGEST   WIFI_INIT_MIN_LARGEST_BLOCK
#endif

static int sta_admin(void *ctx, bool up);
static int ap_admin(void *ctx, bool up);

static int wifi_bring_up(void)
{
    osal_critical_enter(&s_mux);
    bool already = s_initialized;
    bool tearing = s_tearing;
    osal_critical_exit(&s_mux);
    if (tearing) {
        errno = EBUSY;
        return -1;
    }
    if (already) return 0;

    osal_mem_info_t mem;
    osal_mem_info(OSAL_MEM_INTERNAL, &mem);
    size_t free_int = mem.total_free;
    size_t largest  = mem.largest_free;
    if (free_int < WIFI_PREFLIGHT_FREE ||
        largest  < WIFI_PREFLIGHT_LARGEST) {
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

    int sh = netdev_find("wlan0");
    if (sh >= 0) netdev_set_admin_hook(sh, sta_admin, NULL);
    int ah = netdev_find("ap0");
    if (ah >= 0) netdev_set_admin_hook(ah, ap_admin, NULL);

    osal_critical_enter(&s_mux);
    s_initialized = true;
    osal_critical_exit(&s_mux);

    klog_i(TAG, "WiFi driver initialised");
    return 0;
}

static int wifi_init_impl(void)
{
    if (sta_admin_is_down()) return -ENETDOWN;
    int rc = wifi_bring_up();
    if (rc == 0) holder_mark(HOLD_STA);
    return rc;
}

int duneos_wifi_radio_up(void)
{
    return s_initialized && !s_tearing;
}

int duneos_wifi_init(void)
{
    return DUNEOS_SECTION(wifi_init_impl());
}

static int sta_connect_inner(const char *ssid, const char *password, uint32_t timeout_ms)
{
    netmem_mark_t step = netmem_begin();

    /* Arm the attempt and drain any stale signal as late as the bundled seam
     * call permits, so a DISCONNECTED left over from a prior aborted attempt
     * cannot fail this one. Genuine association events arrive after connect
     * (inside hal_wifi_connect_sta), so the attempt is armed before the call. */
    wifi_netif_connect_begin();
    if (!radio_usable()) {
        wifi_netif_connect_abort();
        errno = ENODEV;
        return -1;
    }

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

    if (result == WIFI_CONNECT_STOPPED) {
        hal_wifi_disconnect();
        errno = EINTR;
        return -1;
    }

    if (result == WIFI_CONNECT_CANCELED) {
        klog_w(TAG, "connect cancelled: the radio is going down");
        errno = ENODEV;
        return -1;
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

static int wifi_sta_connect_impl(const char *ssid, const char *password,
                             uint32_t timeout_ms)
{
    if (!ssid || !password) { errno = EINVAL; return -1; }
    if (sta_admin_is_down()) { errno = ENETDOWN; return -1; }
    if (duneos_wifi_init() != 0) return -1;
    unsigned gen;
    if (!radio_enter(&gen)) { errno = ENODEV; return -1; }
    sta_wanted_set(true);
    int rc = sta_connect_inner(ssid, password, timeout_ms);
    radio_leave(gen);
    return rc;
}

int duneos_wifi_sta_connect(const char *ssid, const char *password,
                             uint32_t timeout_ms)
{
    return DUNEOS_SECTION(wifi_sta_connect_impl(ssid, password, timeout_ms));
}

static int scan_inner(duneos_wifi_ap_t *out, int max)
{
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

static int wifi_scan_impl(duneos_wifi_ap_t *out, int max)
{
    if (!out || max <= 0) return -EINVAL;
    if (sta_admin_is_down()) return -ENETDOWN;
    if (duneos_wifi_init() != 0) return -EIO;
    unsigned gen;
    if (!radio_enter(&gen)) return -EIO;
    sta_wanted_set(true);
    int rc = scan_inner(out, max);
    radio_leave(gen);
    return rc;
}

int duneos_wifi_scan(duneos_wifi_ap_t *out, int max)
{
    return DUNEOS_SECTION(wifi_scan_impl(out, max));
}

static int survey_inner(duneos_wifi_bss_t *out, int max, int passive)
{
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

static int wifi_survey_impl(duneos_wifi_bss_t *out, int max, int passive)
{
    if (!out || max <= 0) return -EINVAL;
    if (sta_admin_is_down()) return -ENETDOWN;
    if (duneos_wifi_init() != 0) return -EIO;
    unsigned gen;
    if (!radio_enter(&gen)) return -EIO;
    sta_wanted_set(true);
    int rc = survey_inner(out, max, passive);
    radio_leave(gen);
    return rc;
}

int duneos_wifi_survey(duneos_wifi_bss_t *out, int max, int passive)
{
    return DUNEOS_SECTION(wifi_survey_impl(out, max, passive));
}

static int wifi_sta_disconnect_impl(void)
{
    unsigned gen;
    if (!radio_enter(&gen)) return 0;
    netmem_mark_t step = netmem_begin();
    hal_wifi_disconnect();
    osal_critical_enter(&s_mux);
    bool ap_alive = s_ap.state != AP_DOWN;
    s_sta_wanted = false;
    osal_critical_exit(&s_mux);
    if (!ap_alive) hal_wifi_stop();
    wifi_netif_down();
    netmem_end(NETMEM_STEP_STA_DISCONNECTED, "wlan0", step);
    radio_leave(gen);
    klog_i(TAG, "disconnected");
    return 0;
}

int duneos_wifi_sta_disconnect(void)
{
    return DUNEOS_SECTION(wifi_sta_disconnect_impl());
}

static int wifi_get_info_impl(duneos_net_info_t *info)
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

int duneos_wifi_get_info(duneos_net_info_t *info)
{
    return DUNEOS_SECTION(wifi_get_info_impl(info));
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

static void ap_start_failed(int me)
{
    holder_unmark(me, HOLD_AP);
    ap_state_set(AP_DOWN);
    radio_release_if_idle();
}

static int wifi_ap_start_impl(const char *ssid, const char *psk, int channel, unsigned flags)
{
    if (flags & ~(DUNEOS_WIFI_AP_OPEN | DUNEOS_WIFI_AP_LINK_ONLY | DUNEOS_WIFI_AP_SEC_MASK)) return -EINVAL;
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

    hal_wifi_ap_sec_t sec;
    int arc = wifi_ap_auth_resolve(flags, open, hal_wifi_ap_caps(), &sec);
    if (arc != 0) return arc;

    int me = duneos_getpid();
    osal_critical_enter(&s_mux);
    bool ap_down = s_ap_admin_down;
    bool taken = s_ap.state != AP_DOWN;
    unsigned reaped_at = s_ap.reaped;
    if (!taken && !ap_down) {
        s_ap.state = AP_BUSY;
        s_ap.owner = me;
        holder_mark_locked(me, HOLD_AP);
    }
    osal_critical_exit(&s_mux);
    if (ap_down) return -ENETDOWN;
    if (taken) return -EBUSY;

    errno = 0;
    if (wifi_bring_up() != 0) {
        int e = errno > 0 ? errno : EIO;
        ap_start_failed(me);
        return -e;
    }

    osal_mem_info_t mem;
    osal_mem_info(OSAL_MEM_INTERNAL, &mem);
    if (mem.total_free < WIFI_AP_MIN_FREE_INTERNAL) {
        klog_w(TAG, "soft-AP refused: internal RAM tight (%zu free, %zu needed)",
               mem.total_free, (size_t)WIFI_AP_MIN_FREE_INTERNAL);
        ap_start_failed(me);
        return -ENOMEM;
    }

    uint32_t sta_ip = wifi_netif_ipv4();
    if (!link_only && sta_ip && (sta_ip & WIFI_AP_NETMASK) == (WIFI_AP_IP & WIFI_AP_NETMASK)) {
        ap_start_failed(me);
        return -EADDRINUSE;
    }

    uint8_t mac[6];
    netmem_mark_t step = netmem_begin();
    int rc = hal_wifi_set_mode(HAL_WIFI_MODE_APSTA);
    if (rc == 0) {
        rc = hal_wifi_start_ap(ssid, psk, ch, &sec);
        if (rc == 0) rc = hal_wifi_get_ap_mac(mac);
        if (rc == 0) netmem_end(NETMEM_STEP_AP_LINK_UP, "ap0", step);
        if (rc == 0) rc = wifi_ap_netif_start(mac, link_only);
        if (rc != 0) ap_teardown();
    }
    if (rc != 0) {
        klog_w(TAG, "soft-AP start failed: %d", rc);
        ap_start_failed(me);
        return rc == -ENOTSUP || rc == -ENOMEM || rc == -EINVAL ? rc : -EIO;
    }

    osal_critical_enter(&s_mux);
    bool reaped = s_ap.reaped != reaped_at;
    if (!reaped) {
        s_ap.open    = open;
        s_ap.channel = ch;
        wifi_ap_auth_report(&sec, &s_ap.key_mgmt, &s_ap.cipher);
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
        radio_release_if_idle();
        return -ECANCELED;
    }

    klog_i(TAG, "soft-AP up: channel %d, %s", (int)ch, open ? "open" : "secured");
    return 0;
}

int duneos_wifi_ap_start(const char *ssid, const char *psk, int channel, unsigned flags)
{
    return DUNEOS_SECTION(wifi_ap_start_impl(ssid, psk, channel, flags));
}

static int wifi_ap_stop_impl(void)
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

int duneos_wifi_ap_stop(void)
{
    return DUNEOS_SECTION(wifi_ap_stop_impl());
}

/* Stops a live AP owned by pid, or whoever owns it with any_owner. */
static bool ap_stop_owned(int pid, bool any_owner)
{
    osal_critical_enter(&s_mux);
    bool mine = s_ap.state != AP_DOWN && (any_owner || s_ap.owner == pid);
    if (mine) {
        s_ap.state = AP_BUSY;
        s_ap.reaped++;
    }
    osal_critical_exit(&s_mux);
    if (!mine) return false;

    ap_teardown();
    ap_state_set(AP_DOWN);
    return true;
}

void duneos_wifi_ap_reap(int pid)
{
    bool held = holder_remove(pid);
    bool stopped = ap_stop_owned(pid, false);
    if (stopped) klog_i(TAG, "soft-AP stopped with its app");
    if (held || stopped) radio_release_if_idle();
}

static int wifi_raw_acquire_impl(void)
{
    osal_critical_enter(&s_mux);
    bool ok = s_initialized && !s_tearing;
    if (ok) s_raw_open++;
    osal_critical_exit(&s_mux);
    return ok ? 0 : -ENODEV;
}

int duneos_wifi_raw_acquire(void)
{
    return DUNEOS_SECTION(wifi_raw_acquire_impl());
}

static void wifi_raw_release_impl(void)
{
    osal_critical_enter(&s_mux);
    if (s_raw_open > 0) s_raw_open--;
    osal_critical_exit(&s_mux);
    radio_release_if_idle();
}

void duneos_wifi_raw_release(void)
{
    duneos_supervisor_io_enter();
    wifi_raw_release_impl();
    duneos_supervisor_io_leave();
}

static int sta_admin(void *ctx, bool up)
{
    (void)ctx;
    osal_critical_enter(&s_mux);
    s_sta_admin_down = !up;
    osal_critical_exit(&s_mux);
    if (up) return 0;

    wifi_netif_connect_cancel();
    unsigned gen;
    if (radio_enter(&gen)) {
        netmem_mark_t step = netmem_begin();
        hal_wifi_disconnect();
        sta_wanted_set(false);
        wifi_netif_down();
        netmem_end(NETMEM_STEP_STA_DISCONNECTED, "wlan0", step);
        radio_leave(gen);
    }
    radio_release_if_idle();
    return 0;
}

static int ap_admin(void *ctx, bool up)
{
    (void)ctx;
    osal_critical_enter(&s_mux);
    s_ap_admin_down = !up;
    osal_critical_exit(&s_mux);
    if (up) return 0;

    if (ap_stop_owned(0, true)) klog_i(TAG, "soft-AP stopped: ap0 is down");
    radio_release_if_idle();
    return 0;
}

/* The teardown runs in the task whose call released the last holder, often wpa_supplicant's own,
 * and its calls are no safe point. A stop landing there was forced at DUNEOS_STOP_GRACE_MS and
 * deleted the task with s_tearing set and the radio half released (NET-RAM-04, ADR 060
 * addendum). Two rules now. The drain of a call still inside the radio, which can last
 * seconds, polls a pending stop and gives the teardown up: the state is restored, the leave
 * is the safe point where the stop completes, and the reap of the stopped task retries the
 * release. The release itself (stop, deinit, detach: about a second) is a kernel I/O section,
 * so the force waits for it, bounded by DUNEOS_STOP_DEFER_MAX_MS. */
static bool teardown_gives_way_to_a_stop(void)
{
    if (!duneos_supervisor_stop_pending() && !duneos_supervisor_stop_overdue()) return false;
    osal_critical_enter(&s_mux);
    s_tearing = false;
    osal_critical_exit(&s_mux);
    duneos_supervisor_io_leave();
    return true;
}

static void radio_teardown(void)
{
    osal_critical_enter(&s_mux);
    bool go = s_initialized && !s_tearing && !radio_needed_locked();
    if (go) s_tearing = true;
    osal_critical_exit(&s_mux);
    if (!go) return;

    duneos_supervisor_io_enter();

    for (unsigned waited = 0; waited < TEARDOWN_DRAIN_MS; waited += TEARDOWN_POLL_MS) {
        osal_critical_enter(&s_mux);
        unsigned busy = s_inflight;
        osal_critical_exit(&s_mux);
        if (busy == 0) break;
        if (teardown_gives_way_to_a_stop()) return;
        wifi_netif_connect_cancel();
        osal_delay_ms(TEARDOWN_POLL_MS);
    }
    if (teardown_gives_way_to_a_stop()) return;

    netmem_mark_t step = netmem_begin();
    hal_wifi_disconnect();
    wifi_netif_down();
    int rc = hal_wifi_deinit();
    if (rc != 0) {
        osal_critical_enter(&s_mux);
        s_tearing = false;
        osal_critical_exit(&s_mux);
        static bool kept_logged;
        if (rc == -EOPNOTSUPP) {
            if (!kept_logged) klog_i(TAG, "radio cannot be released: kept up");
            kept_logged = true;
        } else klog_w(TAG, "hal_wifi_deinit: %d", rc);
        duneos_supervisor_io_leave();
        return;
    }

    netmem_mark_t detach = netmem_begin();
    wifi_netif_detach();
    netmem_end(NETMEM_STEP_STA_DETACH, "wlan0", detach);

    osal_critical_enter(&s_mux);
    s_initialized = false;
    s_sta_wanted  = false;
    s_inflight    = 0;
    s_gen++;
    s_tearing     = false;
    osal_critical_exit(&s_mux);
    netmem_end(NETMEM_STEP_DRIVER_DEINIT, "", step);
    klog_i(TAG, "WiFi driver released");
    duneos_supervisor_io_leave();
}

static int wifi_ap_status_impl(duneos_wifi_ap_status_t *out)
{
    if (!out) return -EINVAL;
    memset(out, 0, sizeof(*out));

    osal_critical_enter(&s_mux);
    bool up = s_ap.state == AP_UP;
    if (up) {
        out->owner_pid = s_ap.owner;
        out->open      = s_ap.open;
        out->channel   = s_ap.channel;
        out->key_mgmt  = s_ap.key_mgmt;
        out->cipher    = s_ap.cipher;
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

int duneos_wifi_ap_status(duneos_wifi_ap_status_t *out)
{
    return DUNEOS_SECTION(wifi_ap_status_impl(out));
}

static int wifi_ap_clients_impl(duneos_wifi_ap_client_t *out, int max)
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

int duneos_wifi_ap_clients(duneos_wifi_ap_client_t *out, int max)
{
    return DUNEOS_SECTION(wifi_ap_clients_impl(out, max));
}
