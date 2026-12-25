/*
 * The soft-AP (WIFI-AP-01): drv_wifi.c, wifi_netif.c and wifi_ap_netif.c compiled from the
 * shipped sources against the pthread OSAL, a fake lwIP, a fake hal_wifi, a fake DHCP seam and a
 * fake pid. Each acceptance case of the spec is one function below. The radio, the TCP/IP thread
 * and ESP-IDF's DHCP server are the board's.
 */

#define _GNU_SOURCE
#include <errno.h>
#include <pthread.h>
#include <stdarg.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "duneos/hal_lwip.h"
#include "duneos/hal_wifi.h"
#include "duneos/klog.h"
#include "duneos/net_stack.h"
#include "duneos/osal.h"
#include "duneos/wifi.h"
#include "duneos/net.h"
#include "duneos/netdev.h"
#include "duneos/supervisor.h"
#include "lwip/lwip_sim.h"
#include "tassert.h"

#define KIB 1024u

/* The constants the driver documents: the init pre-flight, and the AP's own. */
#define MIN_FREE_INIT    (55u * KIB)
#define MIN_LARGEST_INIT (16u * KIB)
#define MIN_FREE_AP      (16u * KIB)

#define IP4(a, b, c, d) ((uint32_t)(a) | (uint32_t)(b) << 8 | (uint32_t)(c) << 16 | (uint32_t)(d) << 24)

#define SENTINEL "SENTINEL-PSK-not-a-secret"

enum step {
    S_MODE_APSTA = 1, S_MODE_STA, S_START_AP, S_STOP_AP, S_RADIO_STOP,
    S_DHCPS_START, S_DHCPS_STOP, S_NETIF_ADD_AP, S_NETIF_REMOVE_AP,
};

static struct {
    size_t mem_free, mem_largest;
    int    pid;

    char   log[4096];
    int    warns;

    int    steps[64], nsteps;
    int    ap_hal_calls;

    int    mode, mode_rc, start_rc, mac_rc;
    char   ap_ssid[40], ap_psk[70];
    int    ap_channel_req;
    int    ap_channel_live;
    uint8_t stations[8][6];
    int    nstations;
    int    rx_cb_ap_regs;
    hal_wifi_rx_cb_t ap_rx_cb, sta_rx_cb;
    hal_wifi_event_cb_t ev_cb;
    int    ap_tx_calls, sta_tx_calls;
    int    stop_calls;
    int    deinit_calls, deinit_rc, init_calls, disconnect_calls;
    int    reap_pid_in_start;
    int    reap_pid_in_add;

    int    dhcps_starts, dhcps_stops;
    uint32_t dhcps_ip, dhcps_mask, dhcps_first, dhcps_last;
    void  *dhcps_netif;
    int    dhcps_rc;
    uint8_t lease_mac[4][6];
    uint32_t lease_ip[4];
    int    nleases;

    int    default_calls;
    uint32_t add_ip, add_mask, add_gw;
    unsigned dhcps_flags;
    unsigned ap_caps;
    hal_wifi_ap_sec_t ap_sec;
} g;

static void step(int s)
{
    if (g.nsteps < (int)(sizeof(g.steps) / sizeof(g.steps[0]))) g.steps[g.nsteps++] = s;
}

static int step_at(int s)
{
    for (int i = 0; i < g.nsteps; i++)
        if (g.steps[i] == s) return i;
    return -1;
}

static void clear_steps(void)
{
    g.nsteps = 0;
    g.ap_hal_calls = 0;
}

void klog_write(char level, const char *tag, const char *fmt, ...)
{
    (void)tag;
    size_t used = strlen(g.log);
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(g.log + used, sizeof(g.log) - used, fmt, ap);
    va_end(ap);
    used = strlen(g.log);
    if (used + 1 < sizeof(g.log)) { g.log[used] = '\n'; g.log[used + 1] = '\0'; }
    if (level == 'W' || level == 'w') g.warns++;
}

void osal_mem_info(uint32_t flags, osal_mem_info_t *out)
{
    (void)flags;
    memset(out, 0, sizeof(*out));
    out->total_free   = g.mem_free;
    out->largest_free = g.mem_largest;
}

int duneos_getpid(void) { return g.pid; }

static int s_io_depth;
bool duneos_supervisor_signal_point(void) { return false; }
bool duneos_supervisor_stop_pending(void) { return false; }
bool duneos_supervisor_stop_overdue(void) { return false; }
void duneos_supervisor_io_enter(void) { s_io_depth++; }
void duneos_supervisor_io_leave(void) { s_io_depth--; }

/* The interface ioctls judge the calling app; this suite's caller holds every permission. */
int duneos_supervisor_perm_permit(uint32_t perm, const char *what)
{
    (void)perm; (void)what;
    return 0;
}
bool duneos_supervisor_check_app_writable_ptr(const void *p, size_t len)
{
    (void)len;
    return p != NULL;
}
bool duneos_supervisor_check_user_ptr(const void *p, size_t len)
{
    return duneos_supervisor_check_app_writable_ptr(p, len);
}

/* ---- the simulated lwIP (stubs/lwip/lwip_sim.c), hooked to this suite's step order ---- */

static struct netif *sta_nif(void)
{
    return lwip_sim_find("wl");
}

static struct netif *ap_nif(void)
{
    return netdev_netif(netdev_find("ap0"));
}

static void on_netif_add(struct netif *n)
{
    if (n->name[0] != 'a') return;
    g.add_ip   = n->ip_addr.addr;
    g.add_mask = n->netmask.addr;
    g.add_gw   = n->gw.addr;
    step(S_NETIF_ADD_AP);
}

static void on_netif_remove(struct netif *n)
{
    if (n->name[0] == 'a') step(S_NETIF_REMOVE_AP);
}

/* How many times the soft-AP interface was made the stack's default route. */
static void on_netif_default(struct netif *n)
{
    if (n && n->name[0] == 'a') g.default_calls++;
}

static void after_netif_add(struct netif *n)
{
    if (n && n->name[0] == 'a' && g.reap_pid_in_add) duneos_wifi_ap_reap(g.reap_pid_in_add);
}

static void sta_bind(uint32_t ip)
{
    lwip_sim_bind(sta_nif(), ip, IP4(255, 255, 255, 0), IP4(192, 168, 1, 1));
}

/* ---- fake hal_lwip seam -------------------------------------------------- */

int hal_lwip_start(void) { return 0; }

int hal_lwip_dhcps_start(void *netif, uint32_t ip, uint32_t netmask, uint32_t first, uint32_t last,
                         unsigned flags)
{
    g.ap_hal_calls++;
    step(S_DHCPS_START);
    if (g.dhcps_rc) return g.dhcps_rc;
    g.dhcps_starts++;
    g.dhcps_netif = netif;
    g.dhcps_ip = ip;
    g.dhcps_mask = netmask;
    g.dhcps_first = first;
    g.dhcps_last = last;
    g.dhcps_flags = flags;
    return 0;
}

int hal_lwip_dhcps_stop(void *netif)
{
    (void)netif;
    g.ap_hal_calls++;
    step(S_DHCPS_STOP);
    g.dhcps_stops++;
    return 0;
}

int hal_lwip_dhcps_lease(void *netif, const uint8_t mac[6], uint32_t *ip)
{
    (void)netif;
    for (int i = 0; i < g.nleases; i++) {
        if (memcmp(g.lease_mac[i], mac, 6) == 0) { *ip = g.lease_ip[i]; return 0; }
    }
    return -ENOENT;
}

/* ---- fake hal_wifi seam -------------------------------------------------- */

static const uint8_t STA_MAC[6] = { 0x02, 0x11, 0x22, 0x33, 0x44, 0x55 };
static const uint8_t AP_MAC[6]  = { 0x02, 0x11, 0x22, 0x33, 0x44, 0x56 };

int hal_wifi_init(const hal_wifi_config_t *cfg) { g.mode = cfg->mode; g.init_calls++; return 0; }
int hal_wifi_get_mac(uint8_t mac[6]) { memcpy(mac, STA_MAC, 6); return 0; }
int hal_wifi_scan(hal_wifi_ap_info_t *o, size_t m, int *c) { (void)o; (void)m; *c = 0; return 0; }
int hal_wifi_survey(hal_wifi_ap_info_t *o, size_t m, int *c, bool p) { (void)o; (void)m; (void)p; *c = 0; return 0; }
int hal_wifi_connect_sta(const char *s, const char *p) { (void)s; (void)p; return 0; }
int hal_wifi_disconnect(void) { g.disconnect_calls++; return 0; }
int hal_wifi_connect_again(void) { return 0; }
int hal_wifi_stop(void) { g.stop_calls++; step(S_RADIO_STOP); return 0; }
int hal_wifi_deinit(void)
{
    g.deinit_calls++;
    return g.deinit_rc;
}
int hal_wifi_get_ap_info(hal_wifi_ap_info_t *o) { memset(o, 0, sizeof(*o)); return 0; }
int hal_wifi_get_rssi(int8_t *o) { *o = -40; return 0; }
void hal_wifi_set_event_cb(hal_wifi_event_cb_t cb, void *ctx) { (void)ctx; g.ev_cb = cb; }

int hal_wifi_set_rx_cb(hal_wifi_rx_cb_t cb, void *ctx)
{
    (void)ctx;
    g.sta_rx_cb = cb;
    return 0;
}

int hal_wifi_tx_packet(const uint8_t *data, size_t len)
{
    (void)data; (void)len;
    g.sta_tx_calls++;
    return 0;
}

int hal_wifi_set_mode(hal_wifi_mode_t m)
{
    g.ap_hal_calls++;
    step(m == HAL_WIFI_MODE_APSTA ? S_MODE_APSTA : S_MODE_STA);
    if (g.mode_rc) return g.mode_rc;
    g.mode = m;
    return 0;
}

unsigned hal_wifi_ap_caps(void)
{
    return g.ap_caps;
}

int hal_wifi_start_ap(const char *ssid, const char *psk, uint8_t channel, const hal_wifi_ap_sec_t *sec)
{
    g.ap_hal_calls++;
    g.ap_sec = *sec;
    step(S_START_AP);
    if (g.reap_pid_in_start) duneos_wifi_ap_reap(g.reap_pid_in_start);
    snprintf(g.ap_ssid, sizeof(g.ap_ssid), "%s", ssid);
    snprintf(g.ap_psk, sizeof(g.ap_psk), "%s", psk ? psk : "");
    g.ap_channel_req = channel;
    return g.start_rc;
}

int hal_wifi_stop_ap(void)
{
    g.ap_hal_calls++;
    step(S_STOP_AP);
    return 0;
}

int hal_wifi_get_ap_mac(uint8_t mac[6])
{
    g.ap_hal_calls++;
    if (g.mac_rc) return g.mac_rc;
    memcpy(mac, AP_MAC, 6);
    return 0;
}

int hal_wifi_get_ap_channel(uint8_t *out)
{
    *out = (uint8_t)(g.ap_channel_live ? g.ap_channel_live : g.ap_channel_req);
    return 0;
}

int hal_wifi_ap_stations(uint8_t (*macs)[6], int max)
{
    int n = g.nstations < max ? g.nstations : max;
    for (int i = 0; i < n; i++) memcpy(macs[i], g.stations[i], 6);
    return n;
}

int hal_wifi_set_ap_rx_cb(hal_wifi_rx_cb_t cb, void *ctx)
{
    (void)ctx;
    g.ap_hal_calls++;
    g.ap_rx_cb = cb;
    g.rx_cb_ap_regs++;
    return 0;
}

int hal_wifi_ap_tx_packet(const uint8_t *data, size_t len)
{
    (void)data; (void)len;
    g.ap_tx_calls++;
    return 0;
}

/* ---- helpers ------------------------------------------------------------- */

static void set_mem(size_t free_b, size_t largest_b)
{
    g.mem_free = free_b;
    g.mem_largest = largest_b;
}

static void roomy(void) { set_mem(600u * KIB, 400u * KIB); }

static void stations(int n, const uint8_t macs[][6])
{
    g.nstations = n;
    for (int i = 0; i < n; i++) memcpy(g.stations[i], macs[i], 6);
}

#define ALL_CAPS (HAL_WIFI_AP_CAP_AP | HAL_WIFI_AP_CAP_SAE | HAL_WIFI_AP_CAP_GCMP)

static void fresh_ap(void)
{
    roomy();
    g.ap_caps = ALL_CAPS;
    g.pid = 7;
    g.mode_rc = g.start_rc = g.mac_rc = g.dhcps_rc = 0;
    g.reap_pid_in_start = 0;
    g.reap_pid_in_add = 0;
    g.ap_channel_live = 0;
    g.nstations = 0;
    g.nleases = 0;
    clear_steps();
}

static int start_wpa2(int channel)
{
    return duneos_wifi_ap_start("lab-ap", "passphrase1", channel, 0);
}

static void down(void)
{
    g.pid = 7;
    duneos_wifi_ap_stop();
    clear_steps();
}

/* ---- AC6 ------------------------------------------------------------------ */

static void test_start(void)
{
    fresh_ap();
    CHECK_INT(start_wpa2(6), 0);
    CHECK_INT(g.mode, HAL_WIFI_MODE_APSTA);
    CHECK(step_at(S_MODE_APSTA) >= 0);
    CHECK(step_at(S_MODE_APSTA) < step_at(S_START_AP));
    CHECK_STR(g.ap_ssid, "lab-ap");
    CHECK_INT(g.ap_channel_req, 6);
    CHECK(ap_nif() != NULL);
    CHECK(ap_nif()->up && ap_nif()->link_up);
    CHECK_INT(g.add_ip, IP4(192, 168, 4, 1));
    CHECK_INT(g.add_mask, IP4(255, 255, 255, 0));
    CHECK_INT(g.add_gw, 0);
    CHECK(ap_nif()->name[0] == 'a' && ap_nif()->name[1] == 'p');
    CHECK(memcmp(ap_nif()->hwaddr, AP_MAC, 6) == 0);
    CHECK_INT(g.dhcps_starts, 1);
    CHECK(g.dhcps_netif == ap_nif());
    CHECK_INT(g.dhcps_ip, IP4(192, 168, 4, 1));
    CHECK_INT(g.dhcps_mask, IP4(255, 255, 255, 0));
    CHECK_INT(g.dhcps_first, IP4(192, 168, 4, 2));
    CHECK_INT(g.dhcps_last, IP4(192, 168, 4, 9));
    CHECK(lwip_sim.default_nif != ap_nif());
    CHECK(g.ap_rx_cb != NULL);

    g.ap_channel_live = 11;
    duneos_wifi_ap_status_t st;
    CHECK_INT(duneos_wifi_ap_status(&st), 0);
    CHECK_INT(st.up, 1);
    CHECK_STR(st.ssid, "lab-ap");
    CHECK_INT(st.channel, 11);
    CHECK_INT(st.open, 0);
    CHECK_STR(st.ip, "192.168.4.1");
    CHECK_STR(st.netmask, "255.255.255.0");
    CHECK_INT(st.owner_pid, 7);
    CHECK_INT(st.stations, 0);

    char ntoa[16];
    ip4_addr_t a = { .addr = IP4(192, 168, 4, 1) };
    ip4addr_ntoa_r(&a, ntoa, sizeof(ntoa));
    CHECK_STR(st.ip, ntoa);

    down();
    g.ap_channel_live = 0;

    CHECK_INT(start_wpa2(0), 0);
    CHECK_INT(g.ap_channel_req, 1);
    down();

    CHECK_INT(duneos_wifi_ap_status(&st), 0);
    CHECK_INT(st.up, 0);
    CHECK_INT(st.owner_pid, 0);
    CHECK_STR(st.ssid, "");
    CHECK_INT(duneos_wifi_ap_status(NULL), -EINVAL);
}

/* ---- AC7 ------------------------------------------------------------------ */

static void test_validation(void)
{
    fresh_ap();
    char s33[34], p64[65];
    memset(s33, 'a', 33); s33[33] = '\0';
    memset(p64, 'p', 64); p64[64] = '\0';

    CHECK_INT(duneos_wifi_ap_start("ssid", NULL, 1, 0), -EINVAL);
    CHECK_INT(duneos_wifi_ap_start("ssid", "1234567", 1, 0), -EINVAL);
    CHECK_INT(duneos_wifi_ap_start("ssid", p64, 1, 0), -EINVAL);
    CHECK_INT(duneos_wifi_ap_start(NULL, "passphrase1", 1, 0), -EINVAL);
    CHECK_INT(duneos_wifi_ap_start("", "passphrase1", 1, 0), -EINVAL);
    CHECK_INT(duneos_wifi_ap_start(s33, "passphrase1", 1, 0), -EINVAL);
    CHECK_INT(duneos_wifi_ap_start("ssid", "passphrase1", -1, 0), -EINVAL);
    CHECK_INT(duneos_wifi_ap_start("ssid", "passphrase1", 14, 0), -EINVAL);
    CHECK_INT(duneos_wifi_ap_start("ssid", "passphrase1", 1, DUNEOS_WIFI_AP_OPEN), -EINVAL);
    CHECK_INT(duneos_wifi_ap_start("ssid", "", 1, DUNEOS_WIFI_AP_OPEN), -EINVAL);
    CHECK_INT(duneos_wifi_ap_start("ssid", NULL, 1, 0x2u), -EINVAL);
    CHECK_INT(g.ap_hal_calls, 0);

    CHECK_INT(duneos_wifi_ap_start("ssid", "12345678", 13, 0), 0);
    down();
    char s32[33];
    memset(s32, 'a', 32); s32[32] = '\0';
    char p63[64];
    memset(p63, 'p', 63); p63[63] = '\0';
    CHECK_INT(duneos_wifi_ap_start(s32, p63, 1, 0), 0);
    down();

    CHECK_INT(duneos_wifi_ap_start("open-net", NULL, 3, DUNEOS_WIFI_AP_OPEN), 0);
    CHECK_STR(g.ap_psk, "");
    duneos_wifi_ap_status_t st;
    CHECK_INT(duneos_wifi_ap_status(&st), 0);
    CHECK_INT(st.open, 1);
    down();
}

/* ---- AC8 ------------------------------------------------------------------ */

static void test_ownership(void)
{
    fresh_ap();
    CHECK_INT(start_wpa2(1), 0);

    clear_steps();
    g.pid = 8;
    CHECK_INT(duneos_wifi_ap_start("other", "passphrase1", 1, 0), -EBUSY);
    CHECK_INT(duneos_wifi_ap_stop(), -EPERM);
    CHECK_INT(g.ap_hal_calls, 0);

    g.pid = 7;
    int removes = lwip_sim.removes, dstops = g.dhcps_stops;
    CHECK_INT(duneos_wifi_ap_stop(), 0);
    CHECK_INT(g.dhcps_stops, dstops + 1);
    CHECK_INT(lwip_sim.removes, removes + 1);
    CHECK(step_at(S_STOP_AP) >= 0);
    CHECK(step_at(S_MODE_STA) > step_at(S_STOP_AP));
    CHECK_INT(g.mode, HAL_WIFI_MODE_STA);
    CHECK(step_at(S_DHCPS_STOP) < step_at(S_NETIF_REMOVE_AP));
    CHECK(step_at(S_NETIF_REMOVE_AP) < step_at(S_STOP_AP));
    CHECK(g.ap_rx_cb == NULL);

    clear_steps();
    CHECK_INT(duneos_wifi_ap_stop(), 0);
    g.pid = 8;
    CHECK_INT(duneos_wifi_ap_stop(), 0);
    CHECK_INT(g.ap_hal_calls, 0);

    CHECK_INT(duneos_wifi_ap_start("other", "passphrase1", 1, 0), 0);
    CHECK_INT(duneos_wifi_ap_stop(), 0);
    g.pid = 7;
    clear_steps();
}

/* ---- AC9 ------------------------------------------------------------------ */

static void test_reap(void)
{
    fresh_ap();
    CHECK_INT(start_wpa2(1), 0);

    clear_steps();
    duneos_wifi_ap_reap(99);
    duneos_wifi_ap_reap(0);
    CHECK_INT(g.ap_hal_calls, 0);
    duneos_wifi_ap_status_t st;
    duneos_wifi_ap_status(&st);
    CHECK_INT(st.up, 1);

    int removes = lwip_sim.removes, stops = g.dhcps_stops;
    duneos_wifi_ap_reap(7);
    CHECK_INT(g.dhcps_stops, stops + 1);
    CHECK_INT(lwip_sim.removes, removes + 1);
    CHECK(step_at(S_STOP_AP) >= 0);
    CHECK_INT(g.mode, HAL_WIFI_MODE_STA);
    duneos_wifi_ap_status(&st);
    CHECK_INT(st.up, 0);

    clear_steps();
    duneos_wifi_ap_reap(7);
    CHECK_INT(g.ap_hal_calls, 0);
    CHECK_INT(start_wpa2(1), 0);
    down();
}

/* ---- AC9, a reap while the start is still running --------------------------- */

static int count_steps(int s)
{
    int n = 0;
    for (int i = 0; i < g.nsteps; i++)
        if (g.steps[i] == s) n++;
    return n;
}

static void test_reap_during_start(void)
{
    fresh_ap();
    g.reap_pid_in_start = 7;
    int adds = lwip_sim.adds, removes = lwip_sim.removes;

    CHECK_INT(start_wpa2(1), -ECANCELED);
    g.reap_pid_in_start = 0;

    duneos_wifi_ap_status_t st;
    CHECK_INT(duneos_wifi_ap_status(&st), 0);
    CHECK_INT(st.up, 0);
    CHECK_INT(st.owner_pid, 0);
    CHECK_INT(lwip_sim.adds - adds, lwip_sim.removes - removes);
    CHECK(count_steps(S_STOP_AP) >= 2);
    CHECK_INT(g.mode, HAL_WIFI_MODE_STA);
    CHECK(g.ap_rx_cb == NULL);

    CHECK_INT(start_wpa2(1), 0);
    down();
}

static void test_reap_after_netif_add(void)
{
    fresh_ap();
    g.reap_pid_in_add = 7;
    int adds = lwip_sim.adds, removes = lwip_sim.removes;

    CHECK_INT(start_wpa2(1), -ECANCELED);
    g.reap_pid_in_add = 0;

    CHECK(lwip_sim.adds > adds);
    CHECK_INT(lwip_sim.adds - adds, lwip_sim.removes - removes);

    CHECK_INT(start_wpa2(1), 0);
    down();
}

/* ---- The radio once the AP is gone ------------------------------------------- */

static void test_radio_after_stop(void)
{
    fresh_ap();

    CHECK_INT(start_wpa2(1), 0);
    clear_steps();
    CHECK_INT(duneos_wifi_ap_stop(), 0);
    CHECK(step_at(S_MODE_STA) >= 0);
    CHECK(step_at(S_RADIO_STOP) > step_at(S_MODE_STA));

    duneos_wifi_ap_status_t st;
    CHECK_INT(duneos_wifi_ap_status(&st), 0);
    CHECK_INT(st.up, 0);

    duneos_wifi_ap_t found[2];
    CHECK_INT(duneos_wifi_scan(found, 2), 0);
    CHECK_INT(start_wpa2(1), 0);
    clear_steps();
    CHECK_INT(duneos_wifi_ap_stop(), 0);
    CHECK_INT(step_at(S_RADIO_STOP), -1);

    CHECK_INT(duneos_wifi_sta_disconnect(), 0);
    clear_steps();
}

/* ---- AC10 ----------------------------------------------------------------- */

static void test_sta_independence(void)
{
    fresh_ap();

    /* The AP down: the disconnect stops the radio as it always did. */
    int stops = g.stop_calls;
    CHECK_INT(duneos_wifi_sta_disconnect(), 0);
    CHECK_INT(g.stop_calls, stops + 1);

    CHECK_INT(start_wpa2(1), 0);
    stops = g.stop_calls;
    CHECK_INT(duneos_wifi_sta_disconnect(), 0);
    CHECK_INT(g.stop_calls, stops);

    int defaults = g.default_calls;
    g.ev_cb(HAL_WIFI_EVENT_STA_CONNECTED, NULL);
    sta_bind(IP4(192, 168, 1, 50));
    CHECK(lwip_sim.default_nif == sta_nif());
    CHECK_INT(g.default_calls, defaults);
    duneos_net_info_t info;
    CHECK_INT(duneos_wifi_get_info(&info), 0);
    CHECK_STR(info.ip, "192.168.1.50");
    g.ev_cb(HAL_WIFI_EVENT_STA_DISCONNECTED, NULL);

    /* Only the AP has an address: the station reports not connected. */
    CHECK_INT(duneos_netif_wait_ip(10), -1);
    CHECK_INT(duneos_wifi_get_info(&info), -1);
    down();

    stops = g.stop_calls;
    CHECK_INT(duneos_wifi_sta_disconnect(), 0);
    CHECK_INT(g.stop_calls, stops + 1);
}

/* ---- AC11 ----------------------------------------------------------------- */

static void test_overlap(void)
{
    fresh_ap();
    g.ev_cb(HAL_WIFI_EVENT_STA_CONNECTED, NULL);
    sta_bind(IP4(192, 168, 4, 77));
    clear_steps();

    CHECK_INT(start_wpa2(1), -EADDRINUSE);
    CHECK_INT(g.ap_hal_calls, 0);
    duneos_wifi_ap_status_t st;
    duneos_wifi_ap_status(&st);
    CHECK_INT(st.up, 0);

    g.ev_cb(HAL_WIFI_EVENT_STA_DISCONNECTED, NULL);
    g.ev_cb(HAL_WIFI_EVENT_STA_CONNECTED, NULL);
    sta_bind(IP4(192, 168, 5, 77));
    CHECK_INT(start_wpa2(1), 0);
    down();
    g.ev_cb(HAL_WIFI_EVENT_STA_DISCONNECTED, NULL);
}

/* ---- AC12 ----------------------------------------------------------------- */

static void test_data_path(void)
{
    fresh_ap();
    CHECK_INT(start_wpa2(1), 0);
    g.ev_cb(HAL_WIFI_EVENT_STA_CONNECTED, NULL);
    CHECK(g.sta_rx_cb != NULL);

    uint8_t frame[64];
    memset(frame, 0x5a, sizeof(frame));

    lwip_sim.inputs = 0;
    lwip_sim.input_nif = NULL;
    g.ap_rx_cb(frame, sizeof(frame), NULL);
    CHECK_INT(lwip_sim.inputs, 1);
    CHECK(lwip_sim.input_nif == ap_nif());

    lwip_sim.input_nif = NULL;
    g.sta_rx_cb(frame, sizeof(frame), NULL);
    CHECK_INT(lwip_sim.inputs, 2);
    CHECK(lwip_sim.input_nif == sta_nif());

    struct pbuf one = { NULL, frame, sizeof(frame), sizeof(frame) };
    g.ap_tx_calls = g.sta_tx_calls = 0;
    CHECK_INT(ap_nif()->linkoutput(ap_nif(), &one), ERR_OK);
    CHECK_INT(g.ap_tx_calls, 1);
    CHECK_INT(g.sta_tx_calls, 0);

    CHECK_INT(sta_nif()->linkoutput(sta_nif(), &one), ERR_OK);
    CHECK_INT(g.ap_tx_calls, 1);
    CHECK_INT(g.sta_tx_calls, 1);

    g.ev_cb(HAL_WIFI_EVENT_STA_DISCONNECTED, NULL);
    down();
}

/* ---- AC13 ----------------------------------------------------------------- */

static void test_clients(void)
{
    fresh_ap();
    static const uint8_t macs[2][6] = { { 1, 2, 3, 4, 5, 6 }, { 7, 8, 9, 10, 11, 12 } };
    duneos_wifi_ap_client_t out[4];

    CHECK_INT(duneos_wifi_ap_clients(out, 4), 0);
    CHECK_INT(duneos_wifi_ap_clients(NULL, 4), -EINVAL);
    CHECK_INT(duneos_wifi_ap_clients(out, 0), -EINVAL);

    CHECK_INT(start_wpa2(1), 0);
    stations(2, macs);
    memcpy(g.lease_mac[0], macs[1], 6);
    g.lease_ip[0] = IP4(192, 168, 4, 2);
    g.nleases = 1;

    memset(out, 0xee, sizeof(out));
    CHECK_INT(duneos_wifi_ap_clients(out, 4), 2);
    CHECK(memcmp(out[0].mac, macs[0], 6) == 0);
    CHECK_STR(out[0].ip, "");
    CHECK(memcmp(out[1].mac, macs[1], 6) == 0);
    CHECK_STR(out[1].ip, "192.168.4.2");

    CHECK_INT(duneos_wifi_ap_clients(out, 1), 1);
    CHECK(memcmp(out[0].mac, macs[0], 6) == 0);
    CHECK_INT(duneos_wifi_ap_clients(NULL, 4), -EINVAL);
    CHECK_INT(duneos_wifi_ap_clients(out, 0), -EINVAL);

    duneos_wifi_ap_status_t st;
    CHECK_INT(duneos_wifi_ap_status(&st), 0);
    CHECK_INT(st.stations, 2);

    down();
    CHECK_INT(duneos_wifi_ap_clients(out, 4), 0);
}

/* ---- AC14 ----------------------------------------------------------------- */

static void test_preflight(void)
{
    fresh_ap();
    set_mem(MIN_FREE_AP - 1, 400u * KIB);
    g.log[0] = '\0';
    g.warns = 0;

    CHECK_INT(start_wpa2(1), -ENOMEM);
    CHECK_INT(g.ap_hal_calls, 0);
    CHECK_INT(g.warns, 1);
    CHECK(strstr(g.log, "lab-ap") == NULL);
    CHECK(strstr(g.log, "passphrase1") == NULL);
    duneos_wifi_ap_status_t st;
    duneos_wifi_ap_status(&st);
    CHECK_INT(st.up, 0);

    set_mem(MIN_FREE_AP, 400u * KIB);
    CHECK_INT(start_wpa2(1), 0);
    down();
    roomy();
}

/* ---- AC15 ----------------------------------------------------------------- */

static void test_secrets_never_logged(void)
{
    fresh_ap();
    g.log[0] = '\0';
    static const uint8_t macs[1][6] = { { 1, 2, 3, 4, 5, 6 } };

    fflush(stdout);
    fflush(stderr);
    int so = dup(1), se = dup(2);
    FILE *cap = tmpfile();
    dup2(fileno(cap), 1);
    dup2(fileno(cap), 2);

    int rc = duneos_wifi_ap_start("lab-ap", SENTINEL, 1, 0);
    stations(1, macs);
    duneos_wifi_ap_client_t out[4];
    int nc = duneos_wifi_ap_clients(out, 4);
    duneos_wifi_ap_status_t st;
    duneos_wifi_ap_status(&st);
    int rs = duneos_wifi_ap_stop();
    int rr = duneos_wifi_ap_start("lab-ap", SENTINEL, 1, 0);
    duneos_wifi_ap_reap(7);

    fflush(stdout);
    fflush(stderr);
    dup2(so, 1);
    dup2(se, 2);
    close(so);
    close(se);

    char seen[4096];
    rewind(cap);
    size_t n = fread(seen, 1, sizeof(seen) - 1, cap);
    seen[n] = '\0';
    fclose(cap);

    CHECK_INT(rc, 0);
    CHECK_INT(nc, 1);
    CHECK_INT(rs, 0);
    CHECK_INT(rr, 0);
    CHECK(strlen(g.log) > 0);
    CHECK(strstr(g.log, SENTINEL) == NULL);
    CHECK(strstr(seen, SENTINEL) == NULL);
    CHECK_INT(n, 0);
    g.nstations = 0;
}

/* ---- AC16 (driver side) ---------------------------------------------------- */

static void test_hosted_refusal(void)
{
    fresh_ap();
    g.mode_rc = -ENOTSUP;
    int adds = lwip_sim.adds, starts = g.dhcps_starts;
    CHECK_INT(start_wpa2(1), -ENOTSUP);
    CHECK_INT(lwip_sim.adds, adds);
    CHECK_INT(g.dhcps_starts, starts);
    CHECK_INT(g.ap_hal_calls, 1);
    CHECK_INT(step_at(S_START_AP), -1);
    duneos_wifi_ap_status_t st;
    duneos_wifi_ap_status(&st);
    CHECK_INT(st.up, 0);

    g.mode_rc = 0;
    g.start_rc = -ENOTSUP;
    CHECK_INT(start_wpa2(1), -ENOTSUP);
    CHECK_INT(lwip_sim.adds, adds);
    CHECK_INT(g.mode, HAL_WIFI_MODE_STA);

    g.start_rc = 0;
    g.dhcps_rc = -ENOMEM;
    CHECK_INT(start_wpa2(1), -ENOMEM);
    CHECK_INT(g.mode, HAL_WIFI_MODE_STA);
    CHECK(ap_nif()->up == 0);

    g.dhcps_rc = 0;
    CHECK_INT(start_wpa2(1), 0);
    down();
}

/* ---- AC17 ----------------------------------------------------------------- */

static void test_layout_is_frozen(void)
{
    CHECK_INT(sizeof(duneos_wifi_ap_status_t), 76);
    CHECK_INT(offsetof(duneos_wifi_ap_status_t, owner_pid), 0);
    CHECK_INT(offsetof(duneos_wifi_ap_status_t, ssid), 4);
    CHECK_INT(offsetof(duneos_wifi_ap_status_t, ip), 37);
    CHECK_INT(offsetof(duneos_wifi_ap_status_t, netmask), 53);
    CHECK_INT(offsetof(duneos_wifi_ap_status_t, up), 69);
    CHECK_INT(offsetof(duneos_wifi_ap_status_t, open), 70);
    CHECK_INT(offsetof(duneos_wifi_ap_status_t, channel), 71);
    CHECK_INT(offsetof(duneos_wifi_ap_status_t, stations), 72);
    CHECK_INT(offsetof(duneos_wifi_ap_status_t, key_mgmt), 73);
    CHECK_INT(offsetof(duneos_wifi_ap_status_t, cipher), 74);
    CHECK_INT(offsetof(duneos_wifi_ap_status_t, reserved), 75);

    CHECK_INT(sizeof(duneos_wifi_ap_client_t), 22);
    CHECK_INT(offsetof(duneos_wifi_ap_client_t, mac), 0);
    CHECK_INT(offsetof(duneos_wifi_ap_client_t, ip), 6);
    CHECK_INT(DUNEOS_WIFI_AP_OPEN, 1);
    CHECK_INT(DUNEOS_WIFI_AP_MAX_STATIONS, 4);
}

/* ---- NET-SVC-01 ---------------------------------------------------------------------------- */

static void test_ap_security_request_reaches_the_hal_and_the_status(void)
{
    fresh_ap();
    duneos_wifi_ap_status_t st;

    CHECK_INT(start_wpa2(1), 0);
    CHECK_INT(g.ap_sec.auth, HAL_WIFI_AUTH_WPA2_PSK);
    CHECK_INT(g.ap_sec.cipher, HAL_WIFI_AP_CIPHER_DEFAULT);
    CHECK_INT(g.ap_sec.pmf, HAL_WIFI_AP_PMF_DEFAULT);
    CHECK_INT(duneos_wifi_ap_status(&st), 0);
    CHECK_INT(st.key_mgmt, 2);
    CHECK_INT(st.cipher, 3);
    down();

    CHECK_INT(duneos_wifi_ap_start("lab-ap", NULL, 1, DUNEOS_WIFI_AP_OPEN), 0);
    CHECK_INT(g.ap_sec.auth, HAL_WIFI_AUTH_OPEN);
    CHECK_INT(duneos_wifi_ap_status(&st), 0);
    CHECK_INT(st.key_mgmt, 0);
    CHECK_INT(st.cipher, 0);
    down();

    unsigned sae = DUNEOS_WIFI_AP_KM_SAE | DUNEOS_WIFI_AP_CIPHER_CCMP | DUNEOS_WIFI_AP_PMF_REQUIRED;
    CHECK_INT(duneos_wifi_ap_start("lab-ap", "passphrase1", 1, sae), 0);
    CHECK_INT(g.ap_sec.auth, HAL_WIFI_AUTH_WPA3_PSK);
    CHECK_INT(g.ap_sec.pmf, HAL_WIFI_AP_PMF_REQUIRED);
    CHECK_INT(duneos_wifi_ap_status(&st), 0);
    CHECK_INT(st.key_mgmt, 4);
    CHECK_INT(st.cipher, 2);
    down();

    g.ap_caps = HAL_WIFI_AP_CAP_AP;
    int calls = g.ap_hal_calls;
    CHECK_INT(duneos_wifi_ap_start("lab-ap", "passphrase1", 1, sae), -ENOTSUP);
    CHECK_INT(g.ap_hal_calls, calls);
    g.ap_caps = 0;
    CHECK_INT(start_wpa2(1), -ENOTSUP);
    CHECK_INT(duneos_wifi_ap_start("lab-ap", "passphrase1", 1, 0x8000u), -EINVAL);
    g.ap_caps = ALL_CAPS;
}

/* ---- NET-CORE-01 --------------------------------------------------------------------------- */

static netdev_info_t ap_info(void)
{
    netdev_info_t in;
    CHECK_INT(netdev_info(netdev_find("ap0"), &in), 0);
    return in;
}

static void ap_ioctl_addr(uint32_t ip)
{
    struct duneos_ifreq r;
    memset(&r, 0, sizeof(r));
    memcpy(r.ifr_name, "ap0", 4);
    r.u.in.sin_family = 2;
    r.u.in.sin_addr   = ip;
    CHECK_INT(netdev_ioctl(DUNEOS_SIOCSIFADDR, &r), 0);
}

static void ap_ioctl_dhcps(uint32_t first, uint32_t last, unsigned flags)
{
    struct duneos_ifreq r;
    memset(&r, 0, sizeof(r));
    memcpy(r.ifr_name, "ap0", 4);
    r.u.dhcps.first = first;
    r.u.dhcps.last  = last;
    r.u.dhcps.flags = flags;
    CHECK_INT(netdev_ioctl(DUNEOS_SIOCSDHCPSTART, &r), 0);
}

/* AC20: ap0 is listed from WiFi init on, and a daemon's configuration outlives the AP link. */
static void test_ap0_persistence(void)
{
    fresh_ap();
    CHECK_INT(duneos_wifi_init(), 0);
    netdev_info_t in = ap_info();
    CHECK(!(in.flags & DUNEOS_IFF_UP));
    CHECK_INT(in.ip, 0);

    int adds = lwip_sim.adds, starts = g.dhcps_starts;
    CHECK_INT(duneos_wifi_ap_start("lab-ap", NULL, 1, DUNEOS_WIFI_AP_OPEN | DUNEOS_WIFI_AP_LINK_ONLY), 0);
    in = ap_info();
    CHECK((in.flags & (DUNEOS_IFF_UP | DUNEOS_IFF_RUNNING)) == (DUNEOS_IFF_UP | DUNEOS_IFF_RUNNING));
    CHECK_INT(in.ip, 0);
    CHECK(!in.dhcps);
    CHECK_INT(g.dhcps_starts, starts);
    CHECK_INT(lwip_sim.adds, adds + 1);

    ap_ioctl_addr(IP4(192, 168, 9, 1));
    ap_ioctl_dhcps(IP4(192, 168, 9, 10), IP4(192, 168, 9, 20), DUNEOS_DHCPS_ROUTER);
    CHECK_INT(g.dhcps_starts, starts + 1);
    CHECK_INT(g.dhcps_first, IP4(192, 168, 9, 10));
    CHECK_INT(g.dhcps_flags & HAL_LWIP_DHCPS_ROUTER, HAL_LWIP_DHCPS_ROUTER);

    CHECK_INT(duneos_wifi_ap_stop(), 0);
    in = ap_info();
    CHECK(!(in.flags & (DUNEOS_IFF_UP | DUNEOS_IFF_RUNNING)));
    CHECK_INT(in.ip, IP4(192, 168, 9, 1));
    CHECK(in.dhcps);

    CHECK_INT(duneos_wifi_ap_start("lab-ap", NULL, 1, DUNEOS_WIFI_AP_OPEN | DUNEOS_WIFI_AP_LINK_ONLY), 0);
    in = ap_info();
    CHECK_INT(in.ip, IP4(192, 168, 9, 1));
    CHECK(in.dhcps);
    CHECK_INT(g.dhcps_starts, starts + 2);
    CHECK_INT(g.dhcps_first, IP4(192, 168, 9, 10));
    duneos_wifi_ap_status_t st;
    CHECK_INT(duneos_wifi_ap_status(&st), 0);
    CHECK_STR(st.ip, "192.168.9.1");
    CHECK_INT(duneos_wifi_ap_stop(), 0);

    /* Without the flag the WIFI-AP-01 defaults replace it, and the stop removes them. */
    CHECK_INT(duneos_wifi_ap_start("lab-ap", NULL, 1, DUNEOS_WIFI_AP_OPEN), 0);
    in = ap_info();
    CHECK_INT(in.ip, IP4(192, 168, 4, 1));
    CHECK_INT(in.mask, IP4(255, 255, 255, 0));
    CHECK(in.dhcps);
    CHECK_INT(g.dhcps_first, IP4(192, 168, 4, 2));
    CHECK_INT(g.dhcps_last, IP4(192, 168, 4, 9));
    CHECK_INT(g.dhcps_flags & HAL_LWIP_DHCPS_ROUTER, 0);
    CHECK_INT(duneos_wifi_ap_stop(), 0);
    in = ap_info();
    CHECK_INT(in.ip, 0);
    CHECK(!in.dhcps);
    CHECK(!(in.flags & DUNEOS_IFF_UP));

    CHECK_INT(duneos_wifi_ap_start("lab-ap", NULL, 1, DUNEOS_WIFI_AP_OPEN | 0x4u), -EINVAL);
}

/* The built-in start leaves a DHCP server running, and the kernel refuses an address under it
 * (-EBUSY); ifupdown stops the server first. The stop then removes only the built-in address. */
static void test_ap_stop_removes_only_the_builtin_address(void)
{
    fresh_ap();
    CHECK_INT(duneos_wifi_init(), 0);
    CHECK_INT(duneos_wifi_ap_start("lab-ap", NULL, 1, DUNEOS_WIFI_AP_OPEN), 0);
    netdev_info_t in = ap_info();
    CHECK_INT(in.ip, IP4(192, 168, 4, 1));
    CHECK(in.dhcps);
    CHECK_INT(netdev_set_addr(netdev_find("ap0"), IP4(192, 168, 5, 1), IP4(255, 255, 255, 0)), -EBUSY);

    CHECK_INT(netdev_dhcps_stop(netdev_find("ap0")), 0);
    ap_ioctl_addr(IP4(192, 168, 5, 1));
    CHECK_INT(duneos_wifi_ap_stop(), 0);
    in = ap_info();
    CHECK_INT(in.ip, IP4(192, 168, 5, 1));
    CHECK(!(in.flags & DUNEOS_IFF_UP));

    CHECK_INT(duneos_wifi_ap_start("lab-ap", NULL, 1, DUNEOS_WIFI_AP_OPEN | DUNEOS_WIFI_AP_LINK_ONLY), 0);
    CHECK_INT(duneos_wifi_ap_stop(), 0);

    CHECK_INT(duneos_wifi_ap_start("lab-ap", NULL, 1, DUNEOS_WIFI_AP_OPEN), 0);
    CHECK_INT(ap_info().ip, IP4(192, 168, 4, 1));
    CHECK_INT(duneos_wifi_ap_stop(), 0);
    CHECK_INT(ap_info().ip, 0);
}

/* AC21: the station no longer forces itself default; a wired link with a lower metric keeps it. */
static int eth_tx(void *ctx, const uint8_t *f, size_t n)
{
    (void)ctx; (void)f; (void)n;
    return 0;
}

static void test_station_not_forced_default(void)
{
    fresh_ap();
    CHECK_INT(duneos_wifi_init(), 0);
    netdev_desc_t d = { .name = "eth0", .type = NETDEV_ETHERNET, .mtu = 1500, .metric = 100,
                        .tx = eth_tx, .mac = { 2, 0, 0, 0, 0, 9 } };
    int eth = netdev_register(&d);
    CHECK(eth >= 0);
    CHECK_INT(netdev_set_addr(eth, IP4(10, 0, 0, 2), IP4(255, 255, 255, 0)), 0);
    CHECK_INT(netdev_set_gateway(eth, IP4(10, 0, 0, 1)), 0);
    CHECK_INT(netdev_set_carrier(eth, true), 0);
    CHECK(lwip_sim.default_nif == netdev_netif(eth));

    g.ev_cb(HAL_WIFI_EVENT_STA_CONNECTED, NULL);
    sta_bind(IP4(192, 168, 1, 50));
    CHECK(lwip_sim.default_nif == netdev_netif(eth));
    CHECK_INT(netdev_default(NULL), eth);

    CHECK_INT(netdev_set_carrier(eth, false), 0);
    CHECK(lwip_sim.default_nif == sta_nif());
    g.ev_cb(HAL_WIFI_EVENT_STA_DISCONNECTED, NULL);
    CHECK_INT(netdev_set_method(eth, NETDEV_ADDR_NONE), 0);
}

/* AC16, the soft-AP paths: nothing of the caller reaches lwIP, from a stack the test owns. */
#define STACK_BYTES (256u * 1024u)
static char s_stack[STACK_BYTES] __attribute__((aligned(4096)));

static void *ap_paths(void *unused)
{
    (void)unused;
    duneos_wifi_ap_client_t out[4];
    duneos_wifi_ap_status_t st;
    g.pid = 7;
    duneos_wifi_ap_start("lab-ap", "passphrase1", 1, 0);
    duneos_wifi_ap_status(&st);
    duneos_wifi_ap_clients(out, 4);
    duneos_wifi_ap_stop();
    duneos_wifi_ap_start("lab-ap", NULL, 1, DUNEOS_WIFI_AP_OPEN | DUNEOS_WIFI_AP_LINK_ONLY);
    duneos_wifi_ap_reap(7);
    duneos_wifi_ap_start("lab-ap", "passphrase1", 1, 0);
    duneos_wifi_ap_stop();
    return NULL;
}

static void test_ap_paths_hand_lwip_no_caller_memory(void)
{
    fresh_ap();
    lwip_sim.nseen = 0;
    lwip_sim.api_calls = 0;
    int callbacks = lwip_sim.callbacks;

    pthread_attr_t at;
    pthread_attr_init(&at);
    CHECK_INT(pthread_attr_setstack(&at, s_stack, sizeof(s_stack)), 0);
    pthread_t t;
    CHECK_INT(pthread_create(&t, &at, ap_paths, NULL), 0);
    pthread_join(t, NULL);
    pthread_attr_destroy(&at);

    CHECK(lwip_sim.callbacks > callbacks);
    CHECK(lwip_sim.nseen > 10);
    CHECK(!lwip_sim_saw_within(s_stack, sizeof(s_stack)));
    CHECK_INT(lwip_sim.api_calls, 0);
}


/* ---- NET-RAM-02: administrative down ----------------------------------------------------- */

static int flags_ioctl(const char *name, int cmd, int flags)
{
    struct duneos_ifreq r;
    memset(&r, 0, sizeof(r));
    memcpy(r.ifr_name, name, strlen(name) + 1);
    r.u.flags = (int16_t)flags;
    int rc = netdev_ioctl(cmd, &r);
    return rc == 0 && cmd == DUNEOS_SIOCGIFFLAGS ? r.u.flags : rc;
}

static void reap_everyone(void)
{
    for (int pid = 1; pid < 20; pid++) duneos_wifi_ap_reap(pid);
}

static void test_ifconfig_down_frees_the_radio_and_blocks_connects_until_up(void)
{
    reap_everyone();
    fresh_ap();
    CHECK_INT(duneos_wifi_init(), 0);
    CHECK_INT(start_wpa2(6), 0);
    int deinits = g.deinit_calls, inits = g.init_calls, discs = g.disconnect_calls;

    CHECK_INT(flags_ioctl("wlan0", DUNEOS_SIOCSIFFLAGS, 0), 0);
    CHECK(g.disconnect_calls > discs);
    CHECK((flags_ioctl("wlan0", DUNEOS_SIOCGIFFLAGS, 0) & DUNEOS_IFF_UP) == 0);
    CHECK_INT(g.deinit_calls, deinits);

    CHECK_INT(flags_ioctl("ap0", DUNEOS_SIOCSIFFLAGS, 0), 0);
    duneos_wifi_ap_status_t st;
    CHECK_INT(duneos_wifi_ap_status(&st), 0);
    CHECK_INT(st.up, 0);
    CHECK_INT(g.deinit_calls, deinits + 1);
    CHECK((flags_ioctl("ap0", DUNEOS_SIOCGIFFLAGS, 0) & DUNEOS_IFF_UP) == 0);
    CHECK_INT(duneos_wifi_ap_stop(), 0);

    errno = 0;
    CHECK_INT(duneos_wifi_sta_connect("lab", "pw", 50), -1);
    CHECK_INT(errno, ENETDOWN);
    CHECK_INT(duneos_wifi_ap_start("lab-ap", "passphrase1", 6, 0), -ENETDOWN);
    duneos_wifi_ap_t recs[2];
    CHECK_INT(duneos_wifi_scan(recs, 2), -ENETDOWN);
    CHECK_INT(duneos_wifi_init(), -ENETDOWN);
    CHECK_INT(g.init_calls, inits);

    CHECK_INT(flags_ioctl("wlan0", DUNEOS_SIOCSIFFLAGS, DUNEOS_IFF_UP), 0);
    CHECK_INT(flags_ioctl("ap0", DUNEOS_SIOCSIFFLAGS, DUNEOS_IFF_UP), 0);
    CHECK_INT(g.init_calls, inits);
    CHECK_INT(g.deinit_calls, deinits + 1);

    CHECK_INT(duneos_wifi_init(), 0);
    CHECK_INT(g.init_calls, inits + 1);
    reap_everyone();
}

static void test_ap0_down_stops_an_access_point_its_owner_started(void)
{
    reap_everyone();
    fresh_ap();
    CHECK_INT(start_wpa2(6), 0);
    int stops = g.stop_calls;

    CHECK_INT(flags_ioctl("ap0", DUNEOS_SIOCSIFFLAGS, 0), 0);
    CHECK(g.stop_calls > stops);
    duneos_wifi_ap_status_t st;
    CHECK_INT(duneos_wifi_ap_status(&st), 0);
    CHECK_INT(st.up, 0);
    CHECK_INT(duneos_wifi_ap_stop(), 0);

    CHECK_INT(flags_ioctl("ap0", DUNEOS_SIOCSIFFLAGS, DUNEOS_IFF_UP), 0);
    CHECK_INT(start_wpa2(6), 0);
    down();
    reap_everyone();
}

static void test_a_raw_user_keeps_the_radio_through_an_administrative_down(void)
{
    reap_everyone();
    fresh_ap();
    CHECK_INT(duneos_wifi_init(), 0);
    CHECK_INT(duneos_wifi_raw_acquire(), 0);
    int deinits = g.deinit_calls;

    CHECK_INT(flags_ioctl("wlan0", DUNEOS_SIOCSIFFLAGS, 0), 0);
    CHECK_INT(flags_ioctl("ap0", DUNEOS_SIOCSIFFLAGS, 0), 0);
    CHECK_INT(g.deinit_calls, deinits);

    duneos_wifi_raw_release();
    CHECK_INT(g.deinit_calls, deinits + 1);
    CHECK_INT(flags_ioctl("wlan0", DUNEOS_SIOCSIFFLAGS, DUNEOS_IFF_UP), 0);
    CHECK_INT(flags_ioctl("ap0", DUNEOS_SIOCSIFFLAGS, DUNEOS_IFF_UP), 0);
    reap_everyone();
}

static void test_a_radio_that_cannot_be_released_stays_up_and_says_so_once(void)
{
    reap_everyone();
    fresh_ap();
    g.deinit_rc = -EOPNOTSUPP;
    g.log[0] = '\0';
    CHECK_INT(duneos_wifi_init(), 0);
    int inits = g.init_calls;
    duneos_wifi_ap_reap(g.pid);
    CHECK_INT(duneos_wifi_init(), 0);
    duneos_wifi_ap_reap(g.pid);

    CHECK_INT(g.init_calls, inits);
    int seen = 0;
    for (const char *at = g.log; (at = strstr(at, "radio cannot be released")) != NULL; at++) seen++;
    CHECK_INT(seen, 1);
    CHECK(sta_nif() != NULL);
    g.deinit_rc = 0;
    reap_everyone();
}

int main(void)
{
    g.ap_caps = ALL_CAPS;
    lwip_sim.on_add     = on_netif_add;
    lwip_sim.on_remove  = on_netif_remove;
    lwip_sim.on_default = on_netif_default;
    lwip_sim.after_add  = after_netif_add;
    roomy();
    test_layout_is_frozen();
    test_start();
    test_validation();
    test_ownership();
    test_reap();
    test_reap_during_start();
    test_reap_after_netif_add();
    test_radio_after_stop();
    test_sta_independence();
    test_overlap();
    test_data_path();
    test_clients();
    test_preflight();
    test_hosted_refusal();
    test_ap_security_request_reaches_the_hal_and_the_status();
    test_secrets_never_logged();
    test_ap0_persistence();
    test_ap_stop_removes_only_the_builtin_address();
    test_ap_paths_hand_lwip_no_caller_memory();
    test_station_not_forced_default();
    test_ifconfig_down_frees_the_radio_and_blocks_connects_until_up();
    test_ap0_down_stops_an_access_point_its_owner_started();
    test_a_raw_user_keeps_the_radio_through_an_administrative_down();
    test_a_radio_that_cannot_be_released_stays_up_and_says_so_once();
    return t_report("test_wifi_ap");
}
