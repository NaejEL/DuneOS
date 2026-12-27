/*
 * kernel/duneos_kernel/src/drivers/net/wifi_netif.c — the WiFi station link driver
 * on the netdev registry, compiled from the shipped sources against a simulated
 * lwIP (stubs/lwip/lwip_sim.c) and a fake hal_wifi seam: frames in and out as
 * pbufs, carrier up/down, DHCP-driven IP state and the connect / wait_ip
 * handshakes. Radio and TCP/IP thread are the board's.
 */

#include <errno.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "duneos/hal_wifi.h"
#include "duneos/klog.h"
#include "duneos/netdev.h"
#include "lwip/lwip_sim.h"
#include "wifi_netif.h"
#include "tassert.h"

static volatile bool s_stop;
bool duneos_supervisor_stop_pending(void) { return s_stop; }
static bool s_overdue;
bool duneos_supervisor_stop_overdue(void) { return s_overdue; }
bool duneos_supervisor_signal_point(void) { return false; }
void duneos_supervisor_io_enter(void) {}
void duneos_supervisor_io_leave(void) {}

#define IP4(a, b, c, d) ((uint32_t)(a) | (uint32_t)(b) << 8 | (uint32_t)(c) << 16 | (uint32_t)(d) << 24)

/* ---- fake lwIP ---------------------------------------------------------- */

static struct {
    int  pbuf_live;
    bool fail_pbuf_alloc;
    bool fail_input;
    int  inputs;
    uint8_t in_frame[2048];
    size_t  in_len;
    uint8_t tx_frame[2048];
    size_t  tx_len;
    int     tx_calls;
    int     tx_rc;
    int     rx_cb_regs;
    hal_wifi_rx_cb_t    rx_cb;
    hal_wifi_event_cb_t ev_cb;
} g;

static struct netif *s_nif;

void klog_write(char level, const char *tag, const char *fmt, ...)
{
    (void)level; (void)tag; (void)fmt;
}

char *ip4addr_ntoa_r(const ip4_addr_t *a, char *buf, int buflen)
{
    snprintf(buf, (size_t)buflen, "%u.%u.%u.%u", a->addr & 0xff, (a->addr >> 8) & 0xff,
             (a->addr >> 16) & 0xff, (a->addr >> 24) & 0xff);
    return buf;
}

enum { SEG = 512 };

struct pbuf *pbuf_alloc(int layer, u16_t length, int type)
{
    (void)layer;
    if (g.fail_pbuf_alloc) return NULL;
    struct pbuf *head = NULL, **tail = &head;
    u16_t left = length;
    do {
        u16_t n = (type == PBUF_POOL && left > SEG) ? SEG : left;
        struct pbuf *p = calloc(1, sizeof *p);
        p->payload = calloc(1, n ? n : 1);
        p->len = n;
        p->tot_len = left;
        *tail = p;
        tail = &p->next;
        g.pbuf_live++;
        left = (u16_t)(left - n);
    } while (left);
    return head;
}

err_t pbuf_take(struct pbuf *p, const void *data, u16_t len)
{
    const uint8_t *s = data;
    for (; p && len; p = p->next) {
        u16_t n = p->len < len ? p->len : len;
        memcpy(p->payload, s, n);
        s += n;
        len = (u16_t)(len - n);
    }
    return len ? ERR_MEM : ERR_OK;
}

void pbuf_free(struct pbuf *p)
{
    while (p) {
        struct pbuf *n = p->next;
        free(p->payload);
        free(p);
        g.pbuf_live--;
        p = n;
    }
}

struct pbuf *pbuf_clone(int layer, int type, struct pbuf *p)
{
    if (g.fail_pbuf_alloc) return NULL;
    struct pbuf *c = pbuf_alloc(layer, p->tot_len, type);
    size_t off = 0;
    for (struct pbuf *q = p; q; q = q->next) {
        memcpy((uint8_t *)c->payload + off, q->payload, q->len);
        off += q->len;
    }
    return c;
}

err_t etharp_output(struct netif *n, struct pbuf *p, const ip4_addr_t *ip)
{
    (void)n; (void)p; (void)ip;
    return ERR_OK;
}

err_t tcpip_input(struct pbuf *p, struct netif *inp)
{
    (void)inp;
    if (g.fail_input) return ERR_MEM;
    g.inputs++;
    g.in_len = p->tot_len;
    size_t off = 0;
    for (struct pbuf *q = p; q; q = q->next) {
        memcpy(g.in_frame + off, q->payload, q->len);
        off += q->len;
    }
    pbuf_free(p);
    return ERR_OK;
}

static bool dhcp_on(void)
{
    return lwip_sim.dhcp_starts > lwip_sim.dhcp_stops;
}

/* What lwIP's DHCP client does on a bound lease. */
static void dhcp_bind(uint32_t ip, uint32_t gw, uint32_t mask)
{
    lwip_sim_bind(s_nif, ip, mask, gw);
}

/* ---- fake hal_wifi seam ------------------------------------------------- */

int hal_wifi_tx_packet(const uint8_t *data, size_t len)
{
    g.tx_calls++;
    if (g.tx_rc == 0) {
        memcpy(g.tx_frame, data, len);
        g.tx_len = len;
    }
    return g.tx_rc;
}

int hal_wifi_set_rx_cb(hal_wifi_rx_cb_t cb, void *ctx)
{
    (void)ctx;
    g.rx_cb = cb;
    g.rx_cb_regs++;
    return 0;
}

void hal_wifi_set_event_cb(hal_wifi_event_cb_t cb, void *ctx)
{
    (void)ctx;
    g.ev_cb = cb;
}

/* ---- helpers ------------------------------------------------------------ */

static void sleep_ms(long ms)
{
    struct timespec ts = { ms / 1000, (ms % 1000) * 1000000L };
    nanosleep(&ts, NULL);
}

static void clear_traffic(void)
{
    g.inputs = 0;
    g.in_len = 0;
    g.tx_calls = 0;
    g.tx_len = 0;
    g.tx_rc = 0;
    g.fail_input = false;
    g.fail_pbuf_alloc = false;
}

static void bind_default(void)
{
    dhcp_bind(IP4(192, 168, 1, 50), IP4(192, 168, 1, 1), IP4(255, 255, 255, 0));
}

static void test_attach(void)
{
    static const uint8_t mac[6] = { 0x02, 0x11, 0x22, 0x33, 0x44, 0x55 };

    CHECK_INT(netdev_stack_start(), 0);
    CHECK_INT(wifi_netif_attach(mac), 0);
    CHECK_INT(lwip_sim.adds, 1);
    s_nif = lwip_sim.nifs[0];
    CHECK(s_nif->input == tcpip_input);
    CHECK(s_nif->linkoutput != NULL);
    CHECK(s_nif->output == etharp_output);
    CHECK(lwip_sim.default_nif == NULL);   /* the registry names a default once a route exists */
    CHECK(s_nif->up);
    CHECK(!s_nif->link_up);
    CHECK_INT(s_nif->mtu, 1500);
    CHECK_INT(s_nif->hwaddr_len, 6);
    CHECK(memcmp(s_nif->hwaddr, mac, 6) == 0);
    CHECK(s_nif->name[0] == 'w' && s_nif->name[1] == 'l');
    CHECK((s_nif->flags & NETIF_FLAG_ETHARP) != 0);
    CHECK((s_nif->flags & NETIF_FLAG_ETHERNET) != 0);
    CHECK((s_nif->flags & NETIF_FLAG_BROADCAST) != 0);
    CHECK(s_nif->hostname != NULL);
    CHECK(g.ev_cb != NULL);
    CHECK(g.rx_cb == NULL);

    CHECK_INT(wifi_netif_attach(mac), 0);
    CHECK_INT(lwip_sim.adds, 1);
    CHECK(!wifi_netif_has_ip());
}

static void test_tx(void)
{
    clear_traffic();

    uint8_t frame[64];
    for (size_t i = 0; i < sizeof frame; i++) frame[i] = (uint8_t)(i * 3);
    struct pbuf one = { NULL, frame, sizeof frame, sizeof frame };
    CHECK_INT(s_nif->linkoutput(s_nif, &one), ERR_OK);
    CHECK_INT(g.tx_calls, 1);
    CHECK_INT(g.tx_len, sizeof frame);
    CHECK(memcmp(g.tx_frame, frame, sizeof frame) == 0);
    CHECK_INT(g.pbuf_live, 0);

    /* A TCP segment is a header pbuf chained to a payload pbuf. */
    uint8_t hdr[14], body[100];
    memset(hdr, 0xAA, sizeof hdr);
    memset(body, 0x55, sizeof body);
    struct pbuf tail = { NULL, body, sizeof body, sizeof body };
    struct pbuf head = { &tail, hdr, sizeof hdr + sizeof body, sizeof hdr };
    CHECK_INT(s_nif->linkoutput(s_nif, &head), ERR_OK);
    CHECK_INT(g.tx_len, sizeof hdr + sizeof body);
    CHECK(memcmp(g.tx_frame, hdr, sizeof hdr) == 0);
    CHECK(memcmp(g.tx_frame + sizeof hdr, body, sizeof body) == 0);
    CHECK_INT(g.pbuf_live, 0);

    g.fail_pbuf_alloc = true;
    int calls = g.tx_calls;
    CHECK_INT(s_nif->linkoutput(s_nif, &head), ERR_MEM);
    CHECK_INT(g.tx_calls, calls);
    g.fail_pbuf_alloc = false;

    g.tx_rc = -EIO;
    CHECK_INT(s_nif->linkoutput(s_nif, &one), ERR_IF);
    CHECK_INT(s_nif->linkoutput(s_nif, &head), ERR_IF);
    CHECK_INT(g.pbuf_live, 0);
    clear_traffic();
}

static void test_link_and_rx(void)
{
    clear_traffic();
    CHECK_INT(lwip_sim.link_ups, 0);

    g.ev_cb(HAL_WIFI_EVENT_STA_CONNECTED, NULL);
    CHECK(s_nif->link_up);
    CHECK(dhcp_on());
    CHECK_INT(lwip_sim.dhcp_starts, 1);
    CHECK(g.rx_cb != NULL);
    CHECK(!wifi_netif_has_ip());

    uint8_t frame[1400];
    for (size_t i = 0; i < sizeof frame; i++) frame[i] = (uint8_t)(i ^ 0x5a);

    g.rx_cb(frame, 60, NULL);
    CHECK_INT(g.inputs, 1);
    CHECK_INT(g.in_len, 60);
    CHECK(memcmp(g.in_frame, frame, 60) == 0);

    /* Longer than one pool pbuf: the frame arrives as a chain, byte for byte. */
    g.rx_cb(frame, sizeof frame, NULL);
    CHECK_INT(g.inputs, 2);
    CHECK_INT(g.in_len, sizeof frame);
    CHECK(memcmp(g.in_frame, frame, sizeof frame) == 0);

    g.rx_cb(frame, 0, NULL);
    CHECK_INT(g.inputs, 2);

    g.fail_pbuf_alloc = true;
    g.rx_cb(frame, 60, NULL);
    CHECK_INT(g.inputs, 2);
    g.fail_pbuf_alloc = false;

    /* The TCP/IP mailbox refuses the frame: the pbuf is ours to free. */
    g.fail_input = true;
    g.rx_cb(frame, sizeof frame, NULL);
    g.fail_input = false;
    CHECK_INT(g.inputs, 2);
    CHECK_INT(g.pbuf_live, 0);

    g.ev_cb(HAL_WIFI_EVENT_AP_STACONNECTED, NULL);
    CHECK_INT(lwip_sim.dhcp_starts, 1);
    clear_traffic();
}

static void test_ip_state(void)
{
    duneos_net_info_t *info = wifi_netif_info();

    CHECK(!wifi_netif_has_ip());
    CHECK_STR(info->ip, "");

    bind_default();
    CHECK(wifi_netif_has_ip());
    CHECK_STR(info->ip, "192.168.1.50");
    CHECK_STR(info->gw, "192.168.1.1");
    CHECK_STR(info->netmask, "255.255.255.0");
    CHECK(lwip_sim.default_nif == s_nif);   /* alone, the station is the default route */

    /* Level-triggered: an address already held is returned at once. */
    CHECK_INT(wifi_netif_wait_ip(10), 0);
    CHECK_INT(wifi_netif_wait_ip(10), 0);

    strcpy(info->ssid, "lab");
    info->rssi = -50;
    g.ev_cb(HAL_WIFI_EVENT_STA_DISCONNECTED, NULL);
    CHECK(!wifi_netif_has_ip());
    CHECK_STR(info->ip, "");
    CHECK_STR(info->gw, "");
    CHECK_STR(info->ssid, "");
    CHECK_INT(info->rssi, 0);
    CHECK(!dhcp_on());
    CHECK(!s_nif->link_up);
    CHECK_INT(wifi_netif_wait_ip(20), -1);

    /* A lease on a dead link is not an address: link down alone drops it. */
    g.ev_cb(HAL_WIFI_EVENT_STA_CONNECTED, NULL);
    bind_default();
    CHECK(wifi_netif_has_ip());
    s_nif->link_up = 0;
    lwip_sim_fire(s_nif, LWIP_NSC_LINK_CHANGED);
    CHECK(!wifi_netif_has_ip());
    CHECK_STR(info->ip, "");

    g.ev_cb(HAL_WIFI_EVENT_STA_DISCONNECTED, NULL);
}

static void test_connect_handshake(void)
{
    wifi_netif_connect_begin();
    g.ev_cb(HAL_WIFI_EVENT_STA_CONNECTED, NULL);
    CHECK_INT(wifi_netif_connect_wait(50), WIFI_CONNECT_NONE);

    wifi_netif_connect_begin();
    bind_default();
    CHECK_INT(wifi_netif_connect_wait(1000), WIFI_CONNECT_OK);
    g.ev_cb(HAL_WIFI_EVENT_STA_DISCONNECTED, NULL);

    /* The AP drops us before an address: the attempt fails at once. */
    wifi_netif_connect_begin();
    g.ev_cb(HAL_WIFI_EVENT_STA_CONNECTED, NULL);
    g.ev_cb(HAL_WIFI_EVENT_STA_DISCONNECTED, NULL);
    CHECK_INT(wifi_netif_connect_wait(1000), WIFI_CONNECT_FAIL);

    /* Our own disconnect from the previous network, reported once the next attempt has begun,
     * does not fail it; leaving after it associated does. */
    g.ev_cb(HAL_WIFI_EVENT_STA_CONNECTED, NULL);
    wifi_netif_connect_begin();
    g.ev_cb(HAL_WIFI_EVENT_STA_LEFT, NULL);
    g.ev_cb(HAL_WIFI_EVENT_STA_CONNECTED, NULL);
    bind_default();
    CHECK_INT(wifi_netif_connect_wait(1000), WIFI_CONNECT_OK);
    g.ev_cb(HAL_WIFI_EVENT_STA_LEFT, NULL);
    CHECK(!wifi_netif_has_ip());
    wifi_netif_connect_begin();
    g.ev_cb(HAL_WIFI_EVENT_STA_CONNECTED, NULL);
    g.ev_cb(HAL_WIFI_EVENT_STA_LEFT, NULL);
    CHECK_INT(wifi_netif_connect_wait(1000), WIFI_CONNECT_FAIL);

    /* A disconnect left over from an aborted attempt must not fail the next. */
    g.ev_cb(HAL_WIFI_EVENT_STA_DISCONNECTED, NULL);
    wifi_netif_connect_begin();
    g.ev_cb(HAL_WIFI_EVENT_STA_CONNECTED, NULL);
    bind_default();
    CHECK_INT(wifi_netif_connect_wait(1000), WIFI_CONNECT_OK);
    g.ev_cb(HAL_WIFI_EVENT_STA_DISCONNECTED, NULL);

    /* An address that arrives after the caller gave up does not signal it. */
    wifi_netif_connect_begin();
    wifi_netif_connect_abort();
    g.ev_cb(HAL_WIFI_EVENT_STA_CONNECTED, NULL);
    bind_default();
    wifi_netif_connect_begin();
    CHECK_INT(wifi_netif_connect_wait(30), WIFI_CONNECT_NONE);
    wifi_netif_down();
}

/* An access point that stops in the middle of a join gives the reason of our own disconnect. */
static void test_an_access_point_that_leaves_ends_the_attempt(void)
{
    g.ev_cb(HAL_WIFI_EVENT_STA_LEFT, NULL);         /* the tests before left nothing to report */

    wifi_netif_connect_begin();
    g.ev_cb(HAL_WIFI_EVENT_STA_LEFT, NULL);
    CHECK_INT(wifi_netif_connect_wait(1000), WIFI_CONNECT_FAIL);
    g.ev_cb(HAL_WIFI_EVENT_STA_LEFT, NULL);         /* what the caller's disconnect reports */

    /* The same while we change networks: the first report is ours, the second is not. */
    g.ev_cb(HAL_WIFI_EVENT_STA_CONNECTED, NULL);
    wifi_netif_connect_begin();
    g.ev_cb(HAL_WIFI_EVENT_STA_LEFT, NULL);
    g.ev_cb(HAL_WIFI_EVENT_STA_LEFT, NULL);
    CHECK_INT(wifi_netif_connect_wait(1000), WIFI_CONNECT_FAIL);
    g.ev_cb(HAL_WIFI_EVENT_STA_LEFT, NULL);
}

/* A given-up attempt is followed by our disconnect, whose report may come during the next one. */
static void test_the_report_of_a_given_up_attempt_does_not_end_the_next(void)
{
    enum { TIMED_OUT, REFUSED, ABORTED, CASES };
    for (int how = 0; how < CASES; how++) {
        wifi_netif_connect_begin();
        if (how == REFUSED) g.ev_cb(HAL_WIFI_EVENT_STA_DISCONNECTED, NULL);
        if (how == ABORTED) wifi_netif_connect_abort();
        else CHECK_INT(wifi_netif_connect_wait(30), how == REFUSED ? WIFI_CONNECT_FAIL : WIFI_CONNECT_NONE);
        wifi_netif_connect_begin();
        g.ev_cb(HAL_WIFI_EVENT_STA_LEFT, NULL);
        g.ev_cb(HAL_WIFI_EVENT_STA_CONNECTED, NULL);
        bind_default();
        CHECK_INT(wifi_netif_connect_wait(1000), WIFI_CONNECT_OK);
        g.ev_cb(HAL_WIFI_EVENT_STA_DISCONNECTED, NULL);
    }

    /* A report that never came is not waited for once the next attempt has associated. */
    wifi_netif_connect_begin();
    CHECK_INT(wifi_netif_connect_wait(30), WIFI_CONNECT_NONE);
    wifi_netif_connect_begin();
    g.ev_cb(HAL_WIFI_EVENT_STA_CONNECTED, NULL);
    g.ev_cb(HAL_WIFI_EVENT_STA_LEFT, NULL);
    CHECK_INT(wifi_netif_connect_wait(1000), WIFI_CONNECT_FAIL);
    g.ev_cb(HAL_WIFI_EVENT_STA_LEFT, NULL);
}

static void *stop_later(void *arg)
{
    (void)arg;
    struct timespec nap = { 0, 40 * 1000 * 1000 };
    nanosleep(&nap, NULL);
    s_stop = true;
    return NULL;
}

static void test_a_stop_ends_the_association_wait(void)
{
    wifi_netif_connect_begin();
    pthread_t th;
    CHECK_INT(pthread_create(&th, NULL, stop_later, NULL), 0);
    struct timespec t0, t1;
    clock_gettime(CLOCK_MONOTONIC, &t0);
    CHECK_INT(wifi_netif_connect_wait(30000), WIFI_CONNECT_STOPPED);
    clock_gettime(CLOCK_MONOTONIC, &t1);
    long ms = (t1.tv_sec - t0.tv_sec) * 1000 + (t1.tv_nsec - t0.tv_nsec) / 1000000;
    CHECK(ms < 1000);
    pthread_join(th, NULL);
    s_stop = false;
    wifi_netif_connect_abort();
    wifi_netif_down();
}

static void *go_overdue(void *arg)
{
    (void)arg;
    struct timespec nap = { 0, 120 * 1000 * 1000 };
    nanosleep(&nap, NULL);
    s_overdue = true;
    return NULL;
}

/* The association wait runs inside a kernel section: a stop whose signal a handler took,
 * or SIG_IGN dropped, still ends it once the grace period is over, before the liveness bound. */
static void test_the_association_wait_ends_when_the_grace_of_a_delivered_stop_is_over(void)
{
    wifi_netif_connect_begin();
    pthread_t th;
    CHECK_INT(pthread_create(&th, NULL, go_overdue, NULL), 0);
    struct timespec t0, t1;
    clock_gettime(CLOCK_MONOTONIC, &t0);
    CHECK_INT(wifi_netif_connect_wait(30000), WIFI_CONNECT_STOPPED);
    clock_gettime(CLOCK_MONOTONIC, &t1);
    long ms = (t1.tv_sec - t0.tv_sec) * 1000 + (t1.tv_nsec - t0.tv_nsec) / 1000000;
    CHECK(ms >= 100 && ms < 1000);
    pthread_join(th, NULL);
    s_overdue = false;
    wifi_netif_connect_abort();
    wifi_netif_down();
}

static void *waiter(void *arg)
{
    *(int *)arg = wifi_netif_wait_ip(5000);
    return NULL;
}

static void test_wait_ip_wakes_every_waiter(void)
{
    CHECK(!wifi_netif_has_ip());
    int r1 = 99, r2 = 99;
    pthread_t t1, t2;
    pthread_create(&t1, NULL, waiter, &r1);
    pthread_create(&t2, NULL, waiter, &r2);
    sleep_ms(100);
    CHECK_INT(r1, 99);
    CHECK_INT(r2, 99);

    g.ev_cb(HAL_WIFI_EVENT_STA_CONNECTED, NULL);
    bind_default();
    pthread_join(t1, NULL);
    pthread_join(t2, NULL);
    CHECK_INT(r1, 0);
    CHECK_INT(r2, 0);

    /* A late waiter still returns at once, and a lost address blocks again. */
    CHECK_INT(wifi_netif_wait_ip(10), 0);
    g.ev_cb(HAL_WIFI_EVENT_STA_DISCONNECTED, NULL);
    CHECK_INT(wifi_netif_wait_ip(30), -1);
}

static void test_down(void)
{
    duneos_net_info_t *info = wifi_netif_info();
    strcpy(info->mac, "02:11:22:33:44:55");

    g.ev_cb(HAL_WIFI_EVENT_STA_CONNECTED, NULL);
    bind_default();
    strcpy(info->ssid, "lab");
    CHECK(wifi_netif_has_ip());

    wifi_netif_down();
    CHECK(!wifi_netif_has_ip());
    CHECK(!dhcp_on());
    CHECK(!s_nif->link_up);
    CHECK_STR(info->ip, "");
    CHECK_STR(info->ssid, "");
    CHECK_STR(info->mac, "02:11:22:33:44:55");
    CHECK_INT(wifi_netif_wait_ip(20), -1);
}

int main(void)
{
    test_attach();
    test_tx();
    test_link_and_rx();
    test_ip_state();
    test_connect_handshake();
    test_an_access_point_that_leaves_ends_the_attempt();
    test_the_report_of_a_given_up_attempt_does_not_end_the_next();
    test_a_stop_ends_the_association_wait();
    test_the_association_wait_ends_when_the_grace_of_a_delivered_stop_is_over();
    test_wait_ip_wakes_every_waiter();
    test_down();
    return t_report("test_wifi_netif");
}
