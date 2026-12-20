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

#include "duneos/hal_lwip.h"
#include "duneos/hal_wifi.h"
#include "duneos/klog.h"
#include "duneos/osal.h"
#include "duneos/wifi.h"
#include "lwip/lwip_fake.h"
#include "tassert.h"

#define KIB 1024u

/* The pre-flight thresholds the driver documents: 55 KiB free, 16 KiB largest. */
#define MIN_FREE_INTERNAL    (55u * KIB)
#define MIN_LARGEST_BLOCK    (16u * KIB)

#define IP4(a, b, c, d) ((uint32_t)(a) | (uint32_t)(b) << 8 | (uint32_t)(c) << 16 | (uint32_t)(d) << 24)

const ip4_addr_t lwip_fake_any = { 0 };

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

    int    downs;
    bool   dhcp_on;
    struct netif *nif;
    netif_ext_callback_t *ext;
    hal_wifi_event_cb_t ev_cb;
} g;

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

/* ---- fake lwIP ---------------------------------------------------------- */

char *ip4addr_ntoa_r(const ip4_addr_t *a, char *buf, int buflen)
{
    snprintf(buf, (size_t)buflen, "%u.%u.%u.%u", a->addr & 0xff, (a->addr >> 8) & 0xff,
             (a->addr >> 16) & 0xff, (a->addr >> 24) & 0xff);
    return buf;
}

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

err_t etharp_output(struct netif *n, struct pbuf *p, const ip4_addr_t *ip)
{
    (void)n; (void)p; (void)ip;
    return ERR_OK;
}
err_t tcpip_input(struct pbuf *p, struct netif *inp)
{
    (void)p; (void)inp;
    return ERR_OK;
}

static void fire(netif_nsc_reason_t reason)
{
    if (g.ext && g.ext->fn) g.ext->fn(g.nif, reason, NULL);
}

void netif_add_ext_callback(netif_ext_callback_t *cb, netif_ext_callback_fn fn)
{
    cb->fn = fn;
    g.ext = cb;
}
void netif_remove_ext_callback(netif_ext_callback_t *cb)
{
    cb->fn = NULL;
    g.ext = NULL;
}

err_t netifapi_netif_add(struct netif *n, const ip4_addr_t *ip, const ip4_addr_t *mask,
                         const ip4_addr_t *gw, void *state, netif_init_fn init,
                         netif_input_fn input)
{
    (void)ip; (void)mask; (void)gw; (void)state;
    memset(n, 0, sizeof *n);
    n->input = input;
    g.nif = n;
    step(STEP_NETIF_ADD);
    return init(n);
}
err_t netifapi_netif_remove(struct netif *n) { (void)n; return ERR_OK; }
err_t netifapi_netif_set_default(struct netif *n) { (void)n; return ERR_OK; }
err_t netifapi_netif_set_up(struct netif *n)
{
    n->up = 1;
    fire(LWIP_NSC_STATUS_CHANGED);
    return ERR_OK;
}
err_t netifapi_netif_set_link_up(struct netif *n)
{
    n->link_up = 1;
    fire(LWIP_NSC_LINK_CHANGED);
    return ERR_OK;
}
err_t netifapi_netif_set_link_down(struct netif *n)
{
    n->link_up = 0;
    g.downs++;
    fire(LWIP_NSC_LINK_CHANGED);
    return ERR_OK;
}
err_t netifapi_dhcp_start(struct netif *n) { (void)n; g.dhcp_on = true; return ERR_OK; }
err_t netifapi_dhcp_release_and_stop(struct netif *n)
{
    g.dhcp_on = false;
    if (n->ip_addr.addr) {
        n->ip_addr.addr = n->gw.addr = n->netmask.addr = 0;
        fire(LWIP_NSC_IPV4_SETTINGS_CHANGED | LWIP_NSC_IPV4_ADDRESS_CHANGED);
    }
    return ERR_OK;
}

static void dhcp_bind(void)
{
    g.nif->ip_addr.addr = IP4(192, 168, 1, 50);
    g.nif->gw.addr      = IP4(192, 168, 1, 1);
    g.nif->netmask.addr = IP4(255, 255, 255, 0);
    fire(LWIP_NSC_IPV4_SETTINGS_CHANGED | LWIP_NSC_IPV4_ADDRESS_CHANGED);
}

/* ---- fake hal_lwip / hal_wifi seam -------------------------------------- */

int hal_lwip_start(void)
{
    g.lwip_starts++;
    step(STEP_LWIP_START);
    return 0;
}

/* The soft-AP is test_wifi_ap.c's: these answer so the driver links, and nothing here calls them. */
int duneos_getpid(void) { return 2; }
int hal_lwip_dhcps_start(void *n, uint32_t a, uint32_t b, uint32_t c, uint32_t d)
{
    (void)n; (void)a; (void)b; (void)c; (void)d;
    return -ENOTSUP;
}
int hal_lwip_dhcps_stop(void *n) { (void)n; return 0; }
int hal_lwip_dhcps_lease(const uint8_t m[6], uint32_t *ip) { (void)m; (void)ip; return -ENOENT; }
int hal_wifi_set_mode(hal_wifi_mode_t m) { (void)m; return -ENOTSUP; }
int hal_wifi_start_ap(const char *s, const char *p, uint8_t c) { (void)s; (void)p; (void)c; return -ENOTSUP; }
int hal_wifi_stop_ap(void) { return -ENOTSUP; }
int hal_wifi_get_ap_mac(uint8_t m[6]) { (void)m; return -ENOTSUP; }
int hal_wifi_get_ap_channel(uint8_t *o) { (void)o; return -ENOTSUP; }
int hal_wifi_ap_stations(uint8_t (*m)[6], int max) { (void)m; (void)max; return -ENOTSUP; }
int hal_wifi_set_ap_rx_cb(hal_wifi_rx_cb_t cb, void *ctx) { (void)cb; (void)ctx; return -ENOTSUP; }
int hal_wifi_ap_tx_packet(const uint8_t *d, size_t n) { (void)d; (void)n; return -ENOTSUP; }

int hal_wifi_init(const hal_wifi_config_t *cfg)
{
    g.init_calls++;
    g.init_mode = cfg->mode;
    step(STEP_HAL_INIT);
    return g.init_rc;
}

int hal_wifi_get_mac(uint8_t mac[6])
{
    static const uint8_t m[6] = { 0x02, 0x11, 0x22, 0x33, 0x44, 0x55 };
    memcpy(mac, m, 6);
    return 0;
}

int hal_wifi_scan(hal_wifi_ap_info_t *out, size_t max, int *count)
{
    if (g.scan_rc != 0) return g.scan_rc;
    size_t n = (size_t)g.scan_n < max ? (size_t)g.scan_n : max;
    memcpy(out, g.scan_recs, n * sizeof(*out));
    *count = (int)n;
    return 0;
}

int hal_wifi_survey(hal_wifi_ap_info_t *out, size_t max, int *count, bool passive)
{
    g.survey_calls++;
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

int hal_wifi_disconnect(void)
{
    g.disconnect_calls++;
    return 0;
}

int hal_wifi_stop(void)
{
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
int hal_wifi_tx_packet(const uint8_t *data, size_t len)
{
    (void)data; (void)len;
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
    CHECK_STR(g.nif ? "attached" : "missing", "attached");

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
    CHECK(!g.nif->link_up);
    CHECK(!g.dhcp_on);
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

int main(void)
{
    test_preflight();
    test_init_order_and_idempotence();
    test_connect();
    test_scan();
    test_survey();
    return t_report("test_drv_wifi");
}
