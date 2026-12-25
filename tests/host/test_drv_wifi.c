/*
 * kernel/duneos_kernel/src/drivers/net/drv_wifi.c — the WiFi control plane,
 * compiled from the shipped source together with wifi_netif.c, against the
 * pthread OSAL, a fake lwIP and a fake hal_wifi seam. No ESP-IDF header is
 * reachable from this build: the pre-flight, the single bring-up, the connect
 * outcomes, the scan clean-up, the survey scan type and the disconnect order
 * are all driven from here. The radio and the TCP/IP thread are the board's.
 */

#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <pthread.h>
#include <time.h>
#include <sys/wait.h>
#include <unistd.h>

#include "duneos/hal_lwip.h"
#include "duneos/hal_wifi.h"
#include "duneos/klog.h"
#include "duneos/osal.h"
#include "duneos/net_stack.h"
#include "duneos/netdev.h"
#include "duneos/netmem.h"
#include "duneos/wifi.h"
#include "eth_netif.h"
#include "hal_eth_fake.h"
#include "duneos/supervisor_policy.h"
#include "lwip/lwip_sim.h"
#include "tassert.h"
#include "../../arch/xtensa_esp32s3/hal/wifi_shared.h"

#define KIB 1024u

/* The pre-flight thresholds of drv_wifi.c: 56320 B free with no board figure, a board.yaml
 * `wifi_min_free_internal` (here 44144 B, the CardPuter's) when board_config.h carries one, and
 * 16 KiB largest. The Makefile builds this file both ways; a pytest ties the figures to the source
 * and to the ledger's derivation. */
#ifdef DUNEOS_WIFI_MIN_FREE_INTERNAL
#define MIN_FREE_INTERNAL    ((size_t)DUNEOS_WIFI_MIN_FREE_INTERNAL)
#else
#define MIN_FREE_INTERNAL    56320u
#endif
#ifdef DUNEOS_WIFI_MIN_LARGEST_BLOCK
#define MIN_LARGEST_BLOCK    ((size_t)DUNEOS_WIFI_MIN_LARGEST_BLOCK)
#else
#define MIN_LARGEST_BLOCK    (16u * KIB)
#endif

#define IP4(a, b, c, d) ((uint32_t)(a) | (uint32_t)(b) << 8 | (uint32_t)(c) << 16 | (uint32_t)(d) << 24)

enum connect_mode { CONN_OK, CONN_REFUSED, CONN_TIMEOUT, CONN_CALL_FAILS };

static struct {
    size_t mem_free, mem_largest;
    int    mem_info_calls;
    uint32_t mem_flags;

    int    init_calls, init_rc, init_mode;
    int    lwip_starts;
    int    order[8], order_n;

    enum connect_mode conn;
    int    connect_calls, disconnect_calls, stop_calls, survey_calls;
    bool   last_survey_passive;
    char   ap_ssid[33];

    hal_wifi_ap_info_t scan_recs[8];
    int    scan_n, scan_rc;
    hal_wifi_ap_info_t survey_recs[DUNEOS_WIFI_SURVEY_MAX];
    int    survey_n, survey_rc;
    size_t survey_max_seen;

    hal_wifi_event_cb_t ev_cb;

    int    pid;
    int    deinit_calls, deinit_rc;
    bool   deinitialised;
    int    after_deinit;
    int    hal_touch;
    int    seq[16], seq_n;
    void   (*on_start_ap)(void);
    void   (*on_deinit)(void);
    int    survey_delay_ms;
    volatile bool survey_in_flight;
    bool   deinit_during_survey;
    size_t free_after_init;
    bool   deiniting;
    int    tx_calls, tx_into_released;
} g;

enum { SEQ_STOP_AP = 1, SEQ_DEINIT };

static int s_io_depth;
static bool s_watch_sections;
static int s_hal_outside_section;

static void touch(void)
{
    g.hal_touch++;
    if (s_watch_sections && s_io_depth == 0) s_hal_outside_section++;
    if (g.deinitialised) g.after_deinit++;
}

enum { STEP_HAL_INIT = 1, STEP_LWIP_START, STEP_NETIF_ADD };

static void step(int s) { g.order[g.order_n++] = s; }

void klog_write(char level, const char *tag, const char *fmt, ...)
{
    (void)level; (void)tag; (void)fmt;
}

/* ---- fake osal_mem_info (osal_pthread.c's is renamed away by the Makefile) -- */

void osal_mem_info(uint32_t flags, osal_mem_info_t *out)
{
    g.mem_info_calls++;
    g.mem_flags = flags;
    memset(out, 0, sizeof(*out));
    out->total_free   = g.mem_free;
    out->largest_free = g.mem_largest;
}

/* ---- fake lwIP: the simulated TCP/IP thread (stubs/lwip/lwip_sim.c), with no frame path -- */

struct pbuf *pbuf_alloc(int layer, u16_t length, int type)
{
    (void)layer; (void)length; (void)type;
    return NULL;
}
struct pbuf *pbuf_clone(int layer, int type, struct pbuf *p)
{
    (void)layer; (void)type; (void)p;
    return NULL;
}
err_t pbuf_take(struct pbuf *p, const void *data, u16_t len)
{
    (void)p; (void)data; (void)len;
    return ERR_MEM;
}
void pbuf_free(struct pbuf *p) { (void)p; }

static struct netif *station(void)
{
    return lwip_sim_find("wl");
}

static void on_netif_add(struct netif *n)
{
    (void)n;
    step(STEP_NETIF_ADD);
}

static void dhcp_bind(void)
{
    lwip_sim_bind(station(), IP4(192, 168, 1, 50), IP4(255, 255, 255, 0), IP4(192, 168, 1, 1));
}

/* ---- fake hal_lwip / hal_wifi seam -------------------------------------- */

int hal_lwip_start(void)
{
    g.lwip_starts++;
    step(STEP_LWIP_START);
    return 0;
}

/* A soft-AP the radio always raises, for the holder cases: test_wifi_ap.c drives its details. */
int duneos_getpid(void) { return g.pid ? g.pid : 2; }

/* The kernel I/O section of the supervisor: a stop is not forced while one is open. */
static int  s_io_depth_in_deinit = -1;
static bool s_io_left_after_deinit;
static bool s_deinit_seen;
static bool s_stop_pending;
bool duneos_supervisor_signal_point(void) { return false; }
bool duneos_supervisor_stop_pending(void) { return s_stop_pending; }
static volatile bool s_stop_overdue;
bool duneos_supervisor_stop_overdue(void) { return s_stop_overdue; }
void duneos_supervisor_io_enter(void) { s_io_depth++; }
void duneos_supervisor_io_leave(void)
{
    s_io_depth--;
    if (s_deinit_seen) s_io_left_after_deinit = true;
}
int hal_wifi_set_mode(hal_wifi_mode_t m) { (void)m; touch(); return 0; }
unsigned hal_wifi_ap_caps(void) { return HAL_WIFI_AP_CAP_AP | HAL_WIFI_AP_CAP_SAE | HAL_WIFI_AP_CAP_GCMP; }
int hal_wifi_start_ap(const char *s, const char *p, uint8_t c, const hal_wifi_ap_sec_t *sec)
{
    (void)s; (void)p; (void)c; (void)sec;
    touch();
    if (g.on_start_ap) g.on_start_ap();
    return 0;
}
int hal_wifi_stop_ap(void)
{
    touch();
    g.seq[g.seq_n++] = SEQ_STOP_AP;
    return 0;
}
int hal_wifi_get_ap_mac(uint8_t m[6])
{
    static const uint8_t ap[6] = { 0x02, 0x11, 0x22, 0x33, 0x44, 0x56 };
    memcpy(m, ap, 6);
    return 0;
}
int hal_wifi_get_ap_channel(uint8_t *o) { (void)o; return -ENOTSUP; }
int hal_wifi_ap_stations(uint8_t (*m)[6], int max) { (void)m; (void)max; return 0; }
int hal_wifi_set_ap_rx_cb(hal_wifi_rx_cb_t cb, void *ctx) { (void)cb; (void)ctx; return 0; }
int hal_wifi_ap_tx_packet(const uint8_t *d, size_t n) { (void)d; (void)n; return 0; }

int hal_wifi_init(const hal_wifi_config_t *cfg)
{
    g.init_calls++;
    g.init_mode = cfg->mode;
    g.deinitialised = false;
    if (g.free_after_init) g.mem_free = g.free_after_init;
    step(STEP_HAL_INIT);
    return g.init_rc;
}

int hal_wifi_deinit(void)
{
    s_io_depth_in_deinit = s_io_depth;
    s_deinit_seen = true;
    g.deinit_calls++;
    g.deiniting = true;
    if (g.survey_in_flight) g.deinit_during_survey = true;
    if (g.on_deinit) g.on_deinit();
    g.seq[g.seq_n++] = SEQ_DEINIT;
    g.deiniting = false;
    if (g.deinit_rc == 0) g.deinitialised = true;
    return g.deinit_rc;
}

int hal_wifi_get_mac(uint8_t mac[6])
{
    static const uint8_t m[6] = { 0x02, 0x11, 0x22, 0x33, 0x44, 0x55 };
    memcpy(mac, m, 6);
    return 0;
}

int hal_wifi_scan(hal_wifi_ap_info_t *out, size_t max, int *count)
{
    touch();
    if (g.scan_rc != 0) return g.scan_rc;
    size_t n = (size_t)g.scan_n < max ? (size_t)g.scan_n : max;
    memcpy(out, g.scan_recs, n * sizeof(*out));
    *count = (int)n;
    return 0;
}

int hal_wifi_survey(hal_wifi_ap_info_t *out, size_t max, int *count, bool passive)
{
    g.survey_calls++;
    g.survey_in_flight = true;
    for (int waited = 0; waited < g.survey_delay_ms; waited += 10) usleep(10000);
    g.survey_in_flight = false;
    g.last_survey_passive = passive;
    g.survey_max_seen = max;
    if (g.survey_rc != 0) return g.survey_rc;
    size_t n = (size_t)g.survey_n < max ? (size_t)g.survey_n : max;
    memcpy(out, g.survey_recs, n * sizeof(*out));
    *count = (int)n;
    return 0;
}

static void ev(int event)
{
    if (g.ev_cb) g.ev_cb(event, NULL);
}

int hal_wifi_connect_sta(const char *ssid, const char *psk)
{
    (void)ssid; (void)psk;
    touch();
    g.connect_calls++;
    switch (g.conn) {
    case CONN_OK:
        ev(HAL_WIFI_EVENT_STA_CONNECTED);
        dhcp_bind();
        return 0;
    case CONN_REFUSED:
        ev(HAL_WIFI_EVENT_STA_DISCONNECTED);
        return 0;
    case CONN_TIMEOUT:
        return 0;
    case CONN_CALL_FAILS:
        return -EIO;
    }
    return -EIO;
}

int hal_wifi_connect_again(void) { return 0; }

int hal_wifi_disconnect(void)
{
    touch();
    g.disconnect_calls++;
    return 0;
}

int hal_wifi_stop(void)
{
    touch();
    g.stop_calls++;
    return 0;
}

int hal_wifi_get_ap_info(hal_wifi_ap_info_t *out)
{
    memset(out, 0, sizeof(*out));
    strcpy(out->ssid, g.ap_ssid);
    out->rssi = -48;
    return 0;
}

int hal_wifi_get_rssi(int8_t *out)
{
    *out = -47;
    return 0;
}

void hal_wifi_set_event_cb(hal_wifi_event_cb_t cb, void *ctx)
{
    (void)ctx;
    g.ev_cb = cb;
}
int hal_wifi_set_rx_cb(hal_wifi_rx_cb_t cb, void *ctx)
{
    (void)cb; (void)ctx;
    return 0;
}
/* esp_wifi_internal_tx posts the frame to a queue the radio owns; from the first call of
 * esp_wifi_deinit() that queue is freed, and a post is a send on a stale handle. */
int hal_wifi_tx_packet(const uint8_t *data, size_t len)
{
    (void)data; (void)len;
    g.tx_calls++;
    if (g.deiniting || g.deinitialised) g.tx_into_released++;
    return 0;
}

/* ---- tests -------------------------------------------------------------- */

static void set_mem(size_t free_b, size_t largest_b)
{
    g.mem_free = free_b;
    g.mem_largest = largest_b;
}

static void test_preflight(void)
{
    set_mem(MIN_FREE_INTERNAL - 1, 32 * KIB);
    errno = 0;
    CHECK_INT(duneos_wifi_init(), -1);
    CHECK_INT(errno, ENOMEM);
    CHECK_INT(g.init_calls, 0);
    CHECK_INT(g.lwip_starts, 0);
    CHECK_INT(g.mem_flags, OSAL_MEM_INTERNAL);

    set_mem(80 * KIB, MIN_LARGEST_BLOCK - 1);
    errno = 0;
    CHECK_INT(duneos_wifi_init(), -1);
    CHECK_INT(errno, ENOMEM);
    CHECK_INT(g.init_calls, 0);

    /* A radio that fails to come up is reported and retried, with lwIP untouched. */
    set_mem(MIN_FREE_INTERNAL, MIN_LARGEST_BLOCK);
    g.init_rc = -ENOMEM;
    CHECK_INT(duneos_wifi_init(), -1);
    CHECK_INT(g.init_calls, 1);
    CHECK_INT(g.lwip_starts, 0);
    CHECK_INT(duneos_wifi_sta_disconnect(), 0);
    CHECK_INT(g.stop_calls, 0);
}

static void test_init_order_and_idempotence(void)
{
    g.init_rc = 0;
    g.order_n = 0;
    int calls = g.init_calls;

    CHECK_INT(duneos_wifi_init(), 0);
    CHECK_INT(g.init_calls, calls + 1);
    CHECK_INT(g.init_mode, HAL_WIFI_MODE_STA);
    CHECK_INT(g.lwip_starts, 1);
    CHECK_INT(g.order_n, 3);
    CHECK_INT(g.order[0], STEP_HAL_INIT);
    CHECK_INT(g.order[1], STEP_LWIP_START);
    CHECK_INT(g.order[2], STEP_NETIF_ADD);
    CHECK_STR(station() ? "attached" : "missing", "attached");

    duneos_net_info_t none;
    CHECK_INT(duneos_wifi_get_info(&none), -1);

    int infos = g.mem_info_calls;
    CHECK_INT(duneos_wifi_init(), 0);
    CHECK_INT(g.init_calls, calls + 1);
    CHECK_INT(g.lwip_starts, 1);
    CHECK_INT(g.mem_info_calls, infos);
}

static void test_connect(void)
{
    strcpy(g.ap_ssid, "lab");

    g.conn = CONN_OK;
    int d = g.disconnect_calls;
    CHECK_INT(duneos_wifi_sta_connect("lab", "pw", 500), 0);
    CHECK_INT(g.disconnect_calls, d);

    duneos_net_info_t info;
    CHECK_INT(duneos_wifi_get_info(&info), 0);
    CHECK_STR(info.ip, "192.168.1.50");
    CHECK_STR(info.ssid, "lab");
    CHECK_STR(info.mac, "02:11:22:33:44:55");
    CHECK_INT(info.rssi, -47);
    CHECK_INT(duneos_netif_wait_ip(10), 0);

    CHECK_INT(duneos_wifi_sta_disconnect(), 0);
    CHECK_INT(g.stop_calls, 1);
    CHECK_INT(g.disconnect_calls, d + 1);
    CHECK(!station()->link_up);
    CHECK_INT(lwip_sim.dhcp_starts, lwip_sim.dhcp_stops);
    CHECK_INT(duneos_wifi_get_info(&info), -1);

    /* Three cycles leave the same state behind: no second bring-up. */
    for (int i = 0; i < 3; i++) {
        CHECK_INT(duneos_wifi_sta_connect("lab", "pw", 500), 0);
        CHECK_INT(duneos_wifi_sta_disconnect(), 0);
    }
    CHECK_INT(g.lwip_starts, 1);

    g.conn = CONN_REFUSED;
    d = g.disconnect_calls;
    CHECK_INT(duneos_wifi_sta_connect("lab", "bad", 500), -1);
    CHECK_INT(g.disconnect_calls, d + 1);

    g.conn = CONN_TIMEOUT;
    d = g.disconnect_calls;
    CHECK_INT(duneos_wifi_sta_connect("lab", "pw", 30), -1);
    CHECK_INT(g.disconnect_calls, d + 1);

    g.conn = CONN_CALL_FAILS;
    d = g.disconnect_calls;
    CHECK_INT(duneos_wifi_sta_connect("lab", "pw", 30), -1);
    CHECK_INT(g.disconnect_calls, d + 1);

    errno = 0;
    CHECK_INT(duneos_wifi_sta_connect(NULL, "pw", 30), -1);
    CHECK_INT(errno, EINVAL);
}

static void set_ap(hal_wifi_ap_info_t *r, const char *ssid, int8_t rssi, uint8_t ch,
                   hal_wifi_auth_t auth)
{
    memset(r, 0, sizeof(*r));
    strcpy(r->ssid, ssid);
    r->rssi = rssi;
    r->channel = ch;
    r->auth = auth;
}

static void test_scan(void)
{
    set_ap(&g.scan_recs[0], "home", -40, 1, HAL_WIFI_AUTH_WPA2_PSK);
    set_ap(&g.scan_recs[1], "", -45, 3, HAL_WIFI_AUTH_OPEN);
    set_ap(&g.scan_recs[2], "home", -60, 6, HAL_WIFI_AUTH_WPA2_PSK);
    set_ap(&g.scan_recs[3], "cafe", -70, 11, HAL_WIFI_AUTH_OPEN);
    g.scan_n = 4;

    duneos_wifi_ap_t out[8];
    CHECK_INT(duneos_wifi_scan(out, 8), 2);
    CHECK_STR(out[0].ssid, "home");
    CHECK_INT(out[0].rssi, -40);
    CHECK_INT(out[0].channel, 1);
    CHECK_STR(out[1].ssid, "cafe");

    CHECK_INT(duneos_wifi_scan(out, 1), 1);
    CHECK_STR(out[0].ssid, "home");

    g.scan_rc = -EBUSY;
    CHECK_INT(duneos_wifi_scan(out, 8), -EBUSY);
    g.scan_rc = -EIO;
    CHECK_INT(duneos_wifi_scan(out, 8), -EIO);
    g.scan_rc = 0;

    CHECK_INT(duneos_wifi_scan(NULL, 8), -EINVAL);
}

static void test_survey(void)
{
    set_ap(&g.survey_recs[0], "home", -40, 1, HAL_WIFI_AUTH_WPA3_PSK);
    memcpy(g.survey_recs[0].bssid, "\xaa\xbb\xcc\xdd\xee\xff", 6);
    set_ap(&g.survey_recs[1], "", -55, 6, HAL_WIFI_AUTH_ENTERPRISE);
    g.survey_n = 2;

    duneos_wifi_bss_t out[4];
    CHECK_INT(duneos_wifi_survey(out, 4, 1), 2);
    CHECK(g.last_survey_passive);
    CHECK_STR(out[0].ssid, "home");
    CHECK_INT(out[0].auth, DUNEOS_WIFI_AUTH_WPA3_PSK);
    CHECK_INT(out[0].channel, 1);
    CHECK_INT(out[0].rssi, -40);
    CHECK(memcmp(out[0].bssid, "\xaa\xbb\xcc\xdd\xee\xff", 6) == 0);
    CHECK_INT(out[1].auth, DUNEOS_WIFI_AUTH_ENTERPRISE);
    CHECK_STR(out[1].ssid, "");

    CHECK_INT(duneos_wifi_survey(out, 4, 0), 2);
    CHECK(!g.last_survey_passive);

    CHECK_INT(duneos_wifi_survey(out, 1, 0), 1);
    CHECK_INT(g.survey_max_seen, 1);

    duneos_wifi_bss_t big[DUNEOS_WIFI_SURVEY_MAX + 8];
    CHECK_INT(duneos_wifi_survey(big, DUNEOS_WIFI_SURVEY_MAX + 8, 0), 2);
    CHECK_INT(g.survey_max_seen, DUNEOS_WIFI_SURVEY_MAX);

    g.survey_rc = -EBUSY;
    CHECK_INT(duneos_wifi_survey(out, 4, 0), -EBUSY);
    g.survey_rc = -ETIMEDOUT;
    CHECK_INT(duneos_wifi_survey(out, 4, 0), -EIO);
    g.survey_rc = 0;
    CHECK_INT(duneos_wifi_survey(NULL, 4, 0), -EINVAL);
}


/* ---- radio holders and teardown ------------------------------------------ */

static bool netmem_has(netmem_step_t st)
{
    const netmem_record_t *r = netmem_record();
    for (unsigned i = 0; i < r->count; i++)
        if (r->entries[i].step == st) return true;
    return false;
}

static void quiesce(void)
{
    g.conn = CONN_OK;
    g.init_rc = 0;
    g.deinit_rc = 0;
    set_mem(600 * KIB, 400 * KIB);
    for (int pid = 2; pid < 20; pid++) duneos_wifi_ap_reap(pid);
    g.pid = 0;
}

static int wlan_flags(void)
{
    netdev_info_t in;
    CHECK_INT(netdev_info(netdev_find("wlan0"), &in), 0);
    return (int)in.flags;
}

static void test_reaping_the_only_holder_releases_the_driver(void)
{
    quiesce();
    int inits = g.init_calls, deinits = g.deinit_calls;

    g.pid = 11;
    CHECK_INT(duneos_wifi_init(), 0);
    CHECK_INT(g.init_calls, inits + 1);
    CHECK(station() != NULL);
    CHECK(wlan_flags() & DUNEOS_IFF_UP);

    duneos_wifi_ap_reap(11);
    CHECK_INT(g.deinit_calls, deinits + 1);
    CHECK(netmem_has(NETMEM_STEP_DRIVER_DEINIT));
    CHECK(netmem_has(NETMEM_STEP_STA_DETACH));

    duneos_wifi_ap_reap(11);
    CHECK_INT(g.deinit_calls, deinits + 1);
}

/* NET-RAM-04: the teardown of the last holder blocks for about a second away from any safe
 * point. A stop landing in it was forced at the grace and deleted the task mid-release; the
 * release is now a kernel I/O section, so the force waits and the leave is the safe point. */
static void test_the_teardown_is_a_kernel_io_section_that_ends_after_the_deinit(void)
{
    quiesce();
    g.pid = 11;
    CHECK_INT(duneos_wifi_init(), 0);
    s_io_depth_in_deinit = -1;
    s_io_left_after_deinit = false;
    s_deinit_seen = false;

    duneos_wifi_ap_reap(11);

    CHECK(s_io_depth_in_deinit >= 1);
    CHECK(s_io_left_after_deinit);
    CHECK_INT(s_io_depth, 0);
}

static void test_a_refused_deinit_leaves_the_io_section_too(void)
{
    quiesce();
    g.pid = 11;
    CHECK_INT(duneos_wifi_init(), 0);
    g.deinit_rc = -EOPNOTSUPP;
    s_deinit_seen = false;
    duneos_wifi_ap_reap(11);
    CHECK_INT(s_io_depth, 0);
    g.deinit_rc = 0;
    duneos_wifi_ap_reap(11);
}

/* lwIP keeps the pointer of the netif it was given, whatever the registry does later. */
static struct netif *s_tcpip_netif;

static void send_a_frame_from_the_tcpip_thread(void)
{
    uint8_t frame[60] = { 0 };
    struct pbuf one = { NULL, frame, sizeof frame, sizeof frame };
    (void)s_tcpip_netif->linkoutput(s_tcpip_netif, &one);
}

/* The stop crash of the M5: the daemon is inside the radio release when the TCP/IP thread hands a
 * frame down (an RST for a socket the stopped app left, a DHCP release), and again after the
 * release. Both reached esp_wifi_internal_tx on a driver whose queues were freed. */
static void test_a_frame_handed_down_while_or_after_the_radio_is_released_never_reaches_the_driver(void)
{
    quiesce();
    g.pid = 11;
    CHECK_INT(duneos_wifi_init(), 0);
    ev(HAL_WIFI_EVENT_STA_CONNECTED);
    s_tcpip_netif = station();
    CHECK(s_tcpip_netif != NULL);
    g.tx_calls = g.tx_into_released = 0;
    send_a_frame_from_the_tcpip_thread();
    CHECK_INT(g.tx_calls, 1);

    g.on_deinit = send_a_frame_from_the_tcpip_thread;
    duneos_wifi_ap_reap(11);
    g.on_deinit = NULL;
    send_a_frame_from_the_tcpip_thread();
    CHECK(g.deinitialised);
    CHECK_INT(g.tx_into_released, 0);
    CHECK_INT(g.tx_calls, 1);
}

static void test_the_transmit_path_reopens_with_the_next_association(void)
{
    quiesce();
    g.pid = 11;
    CHECK_INT(duneos_wifi_init(), 0);
    ev(HAL_WIFI_EVENT_STA_CONNECTED);
    s_tcpip_netif = station();
    duneos_wifi_ap_reap(11);
    CHECK_INT(duneos_wifi_init(), 0);
    s_tcpip_netif = station();
    g.tx_calls = 0;
    send_a_frame_from_the_tcpip_thread();
    ev(HAL_WIFI_EVENT_STA_CONNECTED);
    send_a_frame_from_the_tcpip_thread();
    CHECK_INT(g.tx_calls, 1);
    quiesce();
}

static void *survey_thread(void *arg);

/* A stop that lands while the teardown waits for a call still inside the radio: the drain ends,
 * the state is restored and the section left (where the stop completes), the driver is not
 * released half way, and the reap of the stopped task retries the release. */
static void test_a_stop_during_the_drain_ends_the_teardown_and_the_reap_retries_it(void)
{
    quiesce();
    g.pid = 11;
    g.survey_n = 2;
    g.survey_delay_ms = 600;
    int deinits = g.deinit_calls;
    CHECK_INT(duneos_wifi_init(), 0);

    int rc = -99;
    pthread_t th;
    CHECK_INT(pthread_create(&th, NULL, survey_thread, &rc), 0);
    for (int i = 0; i < 500 && !g.survey_in_flight; i++) usleep(2000);
    CHECK(g.survey_in_flight);

    s_stop_pending = true;
    duneos_wifi_ap_reap(11);
    s_stop_pending = false;
    CHECK_INT(g.deinit_calls, deinits);
    CHECK_INT(s_io_depth, 1);
    pthread_join(th, NULL);

    duneos_wifi_raw_release();
    CHECK_INT(g.deinit_calls, deinits + 1);
    CHECK_INT(s_io_depth, 0);
    g.survey_delay_ms = 0;
    g.survey_n = 0;
}

static void *stop_connect_thread(void *arg)
{
    *(int *)arg = duneos_wifi_sta_connect("lab", "pw", 30000);
    return NULL;
}

static long ms_since(const struct timespec *t0)
{
    struct timespec t1;
    clock_gettime(CLOCK_MONOTONIC, &t1);
    return (t1.tv_sec - t0->tv_sec) * 1000 + (t1.tv_nsec - t0->tv_nsec) / 1000000;
}

/* A stop during the association wait: the call returns inside 100 ms, the attempt is
 * cancelled (hal_wifi_disconnect) and no call is left inside the radio, so the release
 * that follows runs at once instead of draining for seconds. */
static void test_a_stop_during_the_association_wait_cancels_the_attempt(void)
{
    quiesce();
    g.pid = 11;
    CHECK_INT(duneos_wifi_init(), 0);
    g.conn = CONN_TIMEOUT;
    int deinits = g.deinit_calls;
    int d = g.disconnect_calls;

    int rc = -99;
    pthread_t th;
    CHECK_INT(pthread_create(&th, NULL, stop_connect_thread, &rc), 0);
    for (int i = 0; i < 500 && g.connect_calls == 0; i++) usleep(2000);
    usleep(120 * 1000);
    CHECK_INT(rc, -99);

    struct timespec t0;
    clock_gettime(CLOCK_MONOTONIC, &t0);
    s_stop_pending = true;
    pthread_join(th, NULL);
    long took = ms_since(&t0);
    s_stop_pending = false;
    CHECK(took < 100);
    CHECK_INT(rc, -1);
    CHECK(g.disconnect_calls > d);

    clock_gettime(CLOCK_MONOTONIC, &t0);
    duneos_wifi_ap_reap(11);
    CHECK_INT(g.deinit_calls, deinits + 1);
    CHECK(ms_since(&t0) < 200);
    CHECK_INT(s_io_depth, 0);
    quiesce();
}

/* A stop during a survey deletes nothing: the survey returns by itself, and the
 * call ends with its result. */
static void test_a_stop_during_a_survey_lets_it_finish(void)
{
    quiesce();
    g.survey_n = 2;
    g.survey_delay_ms = 300;
    set_ap(&g.survey_recs[0], "home", -40, 1, HAL_WIFI_AUTH_WPA2_PSK);
    set_ap(&g.survey_recs[1], "lab", -50, 6, HAL_WIFI_AUTH_WPA2_PSK);
    CHECK_INT(duneos_wifi_init(), 0);
    int deinits = g.deinit_calls;

    int rc = -99;
    pthread_t th;
    CHECK_INT(pthread_create(&th, NULL, survey_thread, &rc), 0);
    for (int i = 0; i < 500 && !g.survey_in_flight; i++) usleep(2000);
    CHECK(g.survey_in_flight);
    s_stop_pending = true;
    pthread_join(th, NULL);
    s_stop_pending = false;
    CHECK_INT(rc, 2);
    CHECK_INT(g.deinit_calls, deinits);
    CHECK_INT(s_io_depth, 0);

    duneos_wifi_raw_release();
    g.survey_delay_ms = 0;
    g.survey_n = 0;
    quiesce();
}

static void test_every_radio_call_of_an_app_runs_in_a_kernel_section(void)
{
    quiesce();
    set_ap(&g.scan_recs[0], "home", -40, 1, HAL_WIFI_AUTH_WPA2_PSK);
    g.scan_n = 1;
    s_hal_outside_section = 0;
    s_watch_sections = true;
    duneos_wifi_ap_t out[4];
    duneos_net_info_t info;
    CHECK_INT(duneos_wifi_init(), 0);
    CHECK_INT(duneos_wifi_scan(out, 4), 1);
    CHECK_INT(duneos_wifi_sta_connect("lab", "pw", 500), 0);
    CHECK_INT(duneos_wifi_get_info(&info), 0);
    CHECK_INT(duneos_wifi_sta_disconnect(), 0);
    s_watch_sections = false;
    CHECK_INT(s_hal_outside_section, 0);
    CHECK_INT(s_io_depth, 0);
    g.scan_n = 0;
    quiesce();
}

static void test_the_stop_deferral_covers_the_radio_release(void)
{
    CHECK(DUNEOS_STOP_DEFER_MAX_MS >= 1500u + 2u * DUNEOS_STOP_GRACE_MS);
    CHECK(DUNEOS_STOP_DEFER_MAX_MS == 15000u);
}

static void test_the_registry_after_teardown_lists_the_station_down_and_back_up(void)
{
    quiesce();
    g.pid = 11;
    CHECK_INT(duneos_wifi_init(), 0);
    CHECK(station() != NULL);
    duneos_wifi_ap_reap(11);

    CHECK(station() == NULL);
    CHECK(netdev_find("wlan0") >= 0);
    CHECK((wlan_flags() & DUNEOS_IFF_UP) == 0);

    CHECK_INT(duneos_wifi_init(), 0);
    CHECK(station() != NULL);
    CHECK(wlan_flags() & DUNEOS_IFF_UP);
    duneos_wifi_ap_reap(11);
}

static void test_a_station_user_keeps_the_radio_while_the_ap_owner_leaves_and_the_reverse(void)
{
    quiesce();
    int deinits = g.deinit_calls;
    g.seq_n = 0;

    g.pid = 11;
    CHECK_INT(duneos_wifi_init(), 0);
    g.pid = 12;
    CHECK_INT(duneos_wifi_ap_start("lab-ap", NULL, 1,
                                   DUNEOS_WIFI_AP_OPEN | DUNEOS_WIFI_AP_LINK_ONLY), 0);

    duneos_wifi_ap_reap(11);
    CHECK_INT(g.deinit_calls, deinits);
    duneos_wifi_ap_status_t st;
    CHECK_INT(duneos_wifi_ap_status(&st), 0);
    CHECK_INT(st.up, 1);

    duneos_wifi_ap_reap(12);
    CHECK_INT(g.deinit_calls, deinits + 1);
    CHECK_INT(duneos_wifi_ap_status(&st), 0);
    CHECK_INT(st.up, 0);
    CHECK(g.seq_n >= 2);
    CHECK_INT(g.seq[g.seq_n - 2], SEQ_STOP_AP);
    CHECK_INT(g.seq[g.seq_n - 1], SEQ_DEINIT);
}

static void test_an_open_raw_descriptor_holds_the_radio(void)
{
    quiesce();
    int deinits = g.deinit_calls;

    CHECK_INT(duneos_wifi_raw_acquire(), -ENODEV);

    g.pid = 11;
    CHECK_INT(duneos_wifi_init(), 0);
    CHECK_INT(duneos_wifi_raw_acquire(), 0);
    duneos_wifi_ap_reap(11);
    CHECK_INT(g.deinit_calls, deinits);

    duneos_wifi_raw_release();
    CHECK_INT(g.deinit_calls, deinits + 1);
}

static void test_three_bring_up_and_release_cycles_balance_and_a_call_after_a_release_works(void)
{
    quiesce();
    int inits = g.init_calls, deinits = g.deinit_calls;

    for (int i = 0; i < 3; i++) {
        g.pid = 11;
        CHECK_INT(duneos_wifi_init(), 0);
        duneos_wifi_ap_reap(11);
    }
    CHECK_INT(g.init_calls - inits, 3);
    CHECK_INT(g.deinit_calls - deinits, 3);

    g.conn = CONN_OK;
    strcpy(g.ap_ssid, "lab");
    CHECK_INT(duneos_wifi_sta_connect("lab", "pw", 500), 0);
    duneos_net_info_t info;
    CHECK_INT(duneos_wifi_get_info(&info), 0);
    duneos_wifi_ap_reap(11);
    CHECK_INT(g.deinit_calls - deinits, 4);
    CHECK_INT(duneos_wifi_get_info(&info), -1);
}

static void test_reaping_a_pid_that_never_used_wifi_calls_no_hal_function(void)
{
    quiesce();
    g.pid = 11;
    CHECK_INT(duneos_wifi_init(), 0);

    int touched = g.hal_touch, deinits = g.deinit_calls;
    duneos_wifi_ap_reap(77);
    duneos_wifi_ap_reap(0);
    CHECK_INT(g.hal_touch, touched);
    CHECK_INT(g.deinit_calls, deinits);

    duneos_wifi_ap_reap(11);
    quiesce();
    touched = g.hal_touch;
    duneos_wifi_ap_reap(78);
    CHECK_INT(g.hal_touch, touched);
}

static void *connect_thread(void *arg)
{
    int *rc = arg;
    *rc = duneos_wifi_sta_connect("lab", "pw", 8000);
    return NULL;
}

static void test_a_teardown_during_a_connect_ends_it_with_no_hal_call_after_the_deinit(void)
{
    quiesce();
    g.pid = 11;
    g.conn = CONN_TIMEOUT;
    CHECK_INT(duneos_wifi_init(), 0);
    int calls = g.connect_calls, after = g.after_deinit, deinits = g.deinit_calls;

    int rc = 0;
    pthread_t th;
    CHECK_INT(pthread_create(&th, NULL, connect_thread, &rc), 0);
    for (int i = 0; i < 500 && g.connect_calls == calls; i++) usleep(2000);
    CHECK_INT(g.connect_calls, calls + 1);

    duneos_wifi_ap_reap(11);
    pthread_join(th, NULL);

    CHECK_INT(rc, -1);
    CHECK_INT(g.deinit_calls, deinits + 1);
    CHECK_INT(g.after_deinit, after);
    g.conn = CONN_OK;
}

static int s_hook_pid, s_disc_before, s_disc_after;

static void reap_the_starter(void)
{
    g.on_start_ap = NULL;
    duneos_wifi_ap_reap(s_hook_pid);
}

static void test_an_owner_reaped_during_its_ap_start_leaves_no_holder_behind(void)
{
    quiesce();
    int deinits = g.deinit_calls;

    g.pid = 12;
    s_hook_pid = 12;
    g.on_start_ap = reap_the_starter;
    CHECK_INT(duneos_wifi_ap_start("lab-ap", NULL, 1,
                                   DUNEOS_WIFI_AP_OPEN | DUNEOS_WIFI_AP_LINK_ONLY), -ECANCELED);
    g.on_start_ap = NULL;
    CHECK_INT(g.deinit_calls, deinits + 1);

    g.pid = 11;
    CHECK_INT(duneos_wifi_init(), 0);
    duneos_wifi_ap_reap(11);
    CHECK_INT(g.deinit_calls, deinits + 2);
}

static void test_a_failed_ap_start_releases_a_driver_it_brought_up(void)
{
    quiesce();
    int deinits = g.deinit_calls;
    g.free_after_init = 8 * KIB;

    g.pid = 12;
    CHECK_INT(duneos_wifi_ap_start("lab-ap", NULL, 1,
                                   DUNEOS_WIFI_AP_OPEN | DUNEOS_WIFI_AP_LINK_ONLY), -ENOMEM);
    CHECK_INT(g.deinit_calls, deinits + 1);
    g.free_after_init = 0;
    quiesce();
}

static void disconnect_inside_the_deinit(void)
{
    g.on_deinit = NULL;
    s_disc_before = g.disconnect_calls;
    CHECK_INT(duneos_wifi_sta_disconnect(), 0);
    s_disc_after = g.disconnect_calls;
}

static void test_a_station_disconnect_during_the_teardown_calls_no_hal_function(void)
{
    quiesce();
    g.pid = 11;
    CHECK_INT(duneos_wifi_init(), 0);
    int after = g.after_deinit;
    g.on_deinit = disconnect_inside_the_deinit;
    duneos_wifi_ap_reap(11);
    CHECK_INT(s_disc_after, s_disc_before);
    CHECK_INT(g.after_deinit, after);

    int touched = g.hal_touch;
    CHECK_INT(duneos_wifi_sta_disconnect(), 0);
    CHECK_INT(g.hal_touch, touched);
}

static void *survey_thread(void *arg)
{
    int *rc = arg;
    duneos_wifi_bss_t out[4];
    *rc = duneos_wifi_survey(out, 4, 1);
    return NULL;
}

static void test_a_teardown_waits_for_a_survey_longer_than_the_old_drain_bound(void)
{
    quiesce();
    g.pid = 11;
    g.survey_n = 2;
    g.survey_delay_ms = 3500;
    g.deinit_during_survey = false;
    int deinits = g.deinit_calls;

    int rc = -99;
    pthread_t th;
    CHECK_INT(pthread_create(&th, NULL, survey_thread, &rc), 0);
    for (int i = 0; i < 500 && !g.survey_in_flight; i++) usleep(2000);
    CHECK(g.survey_in_flight);

    duneos_wifi_ap_reap(11);
    pthread_join(th, NULL);

    CHECK_INT(rc, 2);
    CHECK(!g.deinit_during_survey);
    CHECK_INT(g.deinit_calls, deinits + 1);
    g.survey_delay_ms = 0;
    g.survey_n = 0;
}

/* NET-CORE-02a: the WiFi driver and the Ethernet attach are the two real callers of the one stack
 * start; whichever comes second finds the TCP/IP thread already running. */
static void test_ethernet_attach_after_wifi_starts_no_second_stack(void)
{
    hal_eth_fake_reset();
    const int before = g.lwip_starts;
    CHECK_INT(eth_netif_attach(), 0);
    CHECK_INT(g.lwip_starts, before);
    CHECK_INT(netdev_find("eth0") >= 0, 1);
}

static void test_wifi_init_after_ethernet_attach_starts_one_stack(void)
{
    pid_t p = fork();
    if (p == 0) {
        hal_eth_fake_reset();
        set_mem(MIN_FREE_INTERNAL, MIN_LARGEST_BLOCK);
        g.init_rc = 0;
        CHECK_INT(eth_netif_attach(), 0);
        CHECK_INT(g.lwip_starts, 1);
        CHECK_INT(duneos_wifi_init(), 0);
        CHECK_INT(g.lwip_starts, 1);
        _exit(t_fail != 0);
    }
    int st = 0;
    waitpid(p, &st, 0);
    CHECK(WIFEXITED(st));
    CHECK_INT(WEXITSTATUS(st), 0);
}

/* ---- the NVS and event loop of a bring-up, given back with the driver ------ */

static struct {
    int  nvs_up, nvs_down, loop_up, loop_down, unreg, reg, reg_rc;
    bool nvs_live, loop_live, loop_preexisting;
    int  nvs_rc, loop_rc;
    int  double_free;
} sf;

static int sf_nvs_init(void)
{
    sf.nvs_up++;
    if (sf.nvs_rc) return sf.nvs_rc;
    sf.nvs_live = true;
    return 0;
}

static void sf_nvs_deinit(void)
{
    sf.nvs_down++;
    if (!sf.nvs_live) sf.double_free++;
    sf.nvs_live = false;
}

static int sf_loop_create(void)
{
    sf.loop_up++;
    if (sf.loop_rc) return sf.loop_rc;
    if (sf.loop_preexisting) return -EEXIST;
    sf.loop_live = true;
    return 0;
}

static int sf_handler_register(void)
{
    sf.reg++;
    return sf.reg_rc;
}

static void sf_handler_unregister(void)
{
    sf.unreg++;
}

static void sf_loop_delete(void)
{
    sf.loop_down++;
    if (!sf.loop_live) sf.double_free++;
    sf.loop_live = false;
}

static const wifi_shared_ops_t sf_ops = {
    .nvs_init      = sf_nvs_init,
    .nvs_deinit    = sf_nvs_deinit,
    .loop_create   = sf_loop_create,
    .loop_delete   = sf_loop_delete,
    .handler_register   = sf_handler_register,
    .handler_unregister = sf_handler_unregister,
};

static void test_shared_up_down_up_starts_and_stops_each_service_once_per_cycle(void)
{
    memset(&sf, 0, sizeof(sf));
    CHECK_INT(wifi_shared_up(&sf_ops), 0);
    CHECK(wifi_shared_is_up());
    CHECK(sf.nvs_live && sf.loop_live);
    wifi_shared_handler_attach(&sf_ops, true);

    wifi_shared_down(&sf_ops);
    CHECK(!wifi_shared_is_up());
    CHECK(!sf.nvs_live && !sf.loop_live);
    CHECK_INT(sf.unreg, 1);

    CHECK_INT(wifi_shared_up(&sf_ops), 0);
    CHECK(sf.nvs_live && sf.loop_live);
    CHECK_INT(sf.nvs_up, 2);
    CHECK_INT(sf.loop_up, 2);

    wifi_shared_down(&sf_ops);
    CHECK_INT(sf.nvs_down, 2);
    CHECK_INT(sf.loop_down, 2);
    CHECK_INT(sf.double_free, 0);
}

static void test_shared_a_second_up_or_down_does_nothing(void)
{
    memset(&sf, 0, sizeof(sf));
    CHECK_INT(wifi_shared_up(&sf_ops), 0);
    CHECK_INT(wifi_shared_up(&sf_ops), 0);
    CHECK_INT(sf.nvs_up, 1);
    CHECK_INT(sf.loop_up, 1);

    wifi_shared_down(&sf_ops);
    wifi_shared_down(&sf_ops);
    CHECK_INT(sf.nvs_down, 1);
    CHECK_INT(sf.loop_down, 1);
    CHECK_INT(sf.double_free, 0);
}

static void test_shared_a_down_that_never_came_up_frees_nothing(void)
{
    memset(&sf, 0, sizeof(sf));
    wifi_shared_down(&sf_ops);
    CHECK_INT(sf.nvs_down + sf.loop_down + sf.unreg, 0);
}

static void test_shared_a_loop_somebody_else_made_is_left_in_place(void)
{
    memset(&sf, 0, sizeof(sf));
    sf.loop_preexisting = true;
    sf.loop_live = true;
    CHECK_INT(wifi_shared_up(&sf_ops), 0);
    wifi_shared_down(&sf_ops);
    CHECK_INT(sf.loop_down, 0);
    CHECK(sf.loop_live);
    CHECK_INT(sf.nvs_down, 1);
}

static void test_shared_a_failed_loop_gives_the_nvs_back_and_the_retry_works(void)
{
    memset(&sf, 0, sizeof(sf));
    sf.loop_rc = -ENOMEM;
    CHECK_INT(wifi_shared_up(&sf_ops), -ENOMEM);
    CHECK(!wifi_shared_is_up());
    CHECK(!sf.nvs_live);
    CHECK_INT(sf.nvs_down, 1);

    sf.loop_rc = 0;
    CHECK_INT(wifi_shared_up(&sf_ops), 0);
    CHECK(sf.nvs_live && sf.loop_live);
    wifi_shared_down(&sf_ops);
    CHECK_INT(sf.double_free, 0);
}

static void test_shared_a_failed_nvs_starts_nothing_else(void)
{
    memset(&sf, 0, sizeof(sf));
    sf.nvs_rc = -ENOMEM;
    CHECK_INT(wifi_shared_up(&sf_ops), -ENOMEM);
    CHECK_INT(sf.loop_up, 0);
    CHECK(!wifi_shared_is_up());
    wifi_shared_down(&sf_ops);
    CHECK_INT(sf.nvs_down + sf.loop_down, 0);
}

static void test_shared_the_handler_registers_once_only_with_a_callback_on_a_live_loop(void)
{
    memset(&sf, 0, sizeof(sf));
    wifi_shared_handler_attach(&sf_ops, true);
    CHECK_INT(sf.reg, 0);

    CHECK_INT(wifi_shared_up(&sf_ops), 0);
    wifi_shared_handler_attach(&sf_ops, false);
    CHECK_INT(sf.reg, 0);
    wifi_shared_handler_attach(&sf_ops, true);
    wifi_shared_handler_attach(&sf_ops, true);
    CHECK_INT(sf.reg, 1);

    wifi_shared_down(&sf_ops);
    CHECK_INT(sf.unreg, 1);

    CHECK_INT(wifi_shared_up(&sf_ops), 0);
    wifi_shared_handler_attach(&sf_ops, true);
    CHECK_INT(sf.reg, 2);
    wifi_shared_down(&sf_ops);
    CHECK_INT(sf.unreg, 2);
}

static void test_shared_a_failed_register_is_retried_and_a_foreign_loop_keeps_its_handler(void)
{
    memset(&sf, 0, sizeof(sf));
    CHECK_INT(wifi_shared_up(&sf_ops), 0);
    sf.reg_rc = -ENOMEM;
    wifi_shared_handler_attach(&sf_ops, true);
    sf.reg_rc = 0;
    wifi_shared_handler_attach(&sf_ops, true);
    CHECK_INT(sf.reg, 2);
    wifi_shared_down(&sf_ops);
    CHECK_INT(sf.unreg, 1);

    memset(&sf, 0, sizeof(sf));
    sf.loop_preexisting = true;
    sf.loop_live = true;
    CHECK_INT(wifi_shared_up(&sf_ops), 0);
    wifi_shared_handler_attach(&sf_ops, true);
    wifi_shared_down(&sf_ops);
    CHECK_INT(sf.unreg, 0);
}

int main(void)
{
    lwip_sim.on_add = on_netif_add;
    test_wifi_init_after_ethernet_attach_starts_one_stack();
    test_preflight();
    test_init_order_and_idempotence();
    test_connect();
    test_scan();
    test_survey();
    test_reaping_the_only_holder_releases_the_driver();
    test_the_teardown_is_a_kernel_io_section_that_ends_after_the_deinit();
    test_a_refused_deinit_leaves_the_io_section_too();
    test_a_frame_handed_down_while_or_after_the_radio_is_released_never_reaches_the_driver();
    test_the_transmit_path_reopens_with_the_next_association();
    test_a_stop_during_the_drain_ends_the_teardown_and_the_reap_retries_it();
    test_a_stop_during_the_association_wait_cancels_the_attempt();
    test_a_stop_during_a_survey_lets_it_finish();
    test_every_radio_call_of_an_app_runs_in_a_kernel_section();
    test_the_stop_deferral_covers_the_radio_release();
    test_the_registry_after_teardown_lists_the_station_down_and_back_up();
    test_a_station_user_keeps_the_radio_while_the_ap_owner_leaves_and_the_reverse();
    test_an_open_raw_descriptor_holds_the_radio();
    test_three_bring_up_and_release_cycles_balance_and_a_call_after_a_release_works();
    test_reaping_a_pid_that_never_used_wifi_calls_no_hal_function();
    test_a_teardown_during_a_connect_ends_it_with_no_hal_call_after_the_deinit();
    test_an_owner_reaped_during_its_ap_start_leaves_no_holder_behind();
    test_a_failed_ap_start_releases_a_driver_it_brought_up();
    test_a_station_disconnect_during_the_teardown_calls_no_hal_function();
    test_a_teardown_waits_for_a_survey_longer_than_the_old_drain_bound();
    test_ethernet_attach_after_wifi_starts_no_second_stack();
    test_shared_up_down_up_starts_and_stops_each_service_once_per_cycle();
    test_shared_a_second_up_or_down_does_nothing();
    test_shared_a_down_that_never_came_up_frees_nothing();
    test_shared_a_loop_somebody_else_made_is_left_in_place();
    test_shared_a_failed_loop_gives_the_nvs_back_and_the_retry_works();
    test_shared_a_failed_nvs_starts_nothing_else();
    test_shared_the_handler_registers_once_only_with_a_callback_on_a_live_loop();
    test_shared_a_failed_register_is_retried_and_a_foreign_loop_keeps_its_handler();
    return t_report("test_drv_wifi");
}
