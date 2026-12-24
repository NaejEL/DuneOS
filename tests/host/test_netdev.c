/*
 * The network-interface registry (NET-CORE-01, ADR 079): netdev.c and netdev_ioctl.c compiled from
 * the shipped sources against the simulated lwIP (stubs/lwip/lwip_sim.c), fake link drivers and a
 * fake DHCP-server seam. Each acceptance case of the spec is one function below. The radio, the
 * TCP/IP thread and ESP-IDF's DHCP server are the board's.
 */
#define _GNU_SOURCE
#include <errno.h>
#include <pthread.h>
#include <sched.h>
#include <stdarg.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>

#include "duneos/hal_lwip.h"
#include "duneos/klog.h"
#include "duneos/net.h"
#include "duneos/net_stack.h"
#include "duneos/netdev.h"
#include "duneos/osal.h"
#include "duneos/supervisor.h"
#include "lwip/lwip_sim.h"
#include "tassert.h"

bool duneos_supervisor_stop_pending(void) { return false; }
bool duneos_supervisor_signal_point(void) { return false; }
void duneos_supervisor_io_enter(void) {}
void duneos_supervisor_io_leave(void) {}

#define IP4(a, b, c, d) ((uint32_t)(a) | (uint32_t)(b) << 8 | (uint32_t)(c) << 16 | (uint32_t)(d) << 24)
#define MASK24 IP4(255, 255, 255, 0)

/* ---- the supervisor, as far as the registry reaches it ------------------------------------- */

static unsigned g_perms = ~0u;
static int      g_warns;

void klog_write(char level, const char *tag, const char *fmt, ...)
{
    (void)tag; (void)fmt;
    if (level == 'W' || level == 'w') g_warns++;
}

int duneos_supervisor_perm_permit(uint32_t perm, const char *what)
{
    (void)what;
    if ((perm & ~g_perms) == 0) return 0;
    g_warns++;
    return -EPERM;
}

bool duneos_supervisor_check_app_writable_ptr(const void *p, size_t len)
{
    (void)len;
    return p != NULL;
}

/* The app's memory as the checker sees it: [g_lo, g_hi), and every range asked about. */
static uintptr_t g_lo, g_hi = UINTPTR_MAX;
static struct { uintptr_t lo, hi; } g_asked[64];
static int g_asked_n;

bool duneos_supervisor_check_user_ptr(const void *p, size_t len)
{
    const uintptr_t lo = (uintptr_t)p;
    if (g_asked_n < 64) {
        g_asked[g_asked_n].lo = lo;
        g_asked[g_asked_n].hi = lo + len;
        g_asked_n++;
    }
    return duneos_supervisor_check_app_writable_ptr(p, len) && lo >= g_lo && len <= g_hi - lo;
}

/* ---- the fake DHCP-server seam ----------------------------------------------------------------- */

static bool g_srv_timeout;

static struct {
    bool     used;
    void    *netif;
    uint32_t ip, mask, first, last;
    unsigned flags;
} fsrv[4];

static int srv_count(void)
{
    int n = 0;
    for (int i = 0; i < 4; i++) n += fsrv[i].used;
    return n;
}

static int srv_find(void *netif)
{
    for (int i = 0; i < 4; i++)
        if (fsrv[i].used && fsrv[i].netif == netif) return i;
    return -1;
}

int hal_lwip_dhcps_start(void *netif, uint32_t ip, uint32_t netmask, uint32_t first, uint32_t last,
                         unsigned flags)
{
    lwip_sim_note(netif);
    if (srv_find(netif) >= 0) return -EEXIST;
    for (int i = 0; i < 4; i++) {
        if (fsrv[i].used) continue;
        fsrv[i].used = true;
        fsrv[i].netif = netif;
        fsrv[i].ip = ip;
        fsrv[i].mask = netmask;
        fsrv[i].first = first;
        fsrv[i].last = last;
        fsrv[i].flags = flags;
        /* The caller's wait ran out, the request goes on: the server starts anyway. */
        return g_srv_timeout ? -ETIMEDOUT : 0;
    }
    return -ENOMEM;
}

int hal_lwip_dhcps_stop(void *netif)
{
    lwip_sim_note(netif);
    int i = srv_find(netif);
    if (i >= 0) fsrv[i].used = false;
    return 0;
}

int hal_lwip_dhcps_lease(void *netif, const uint8_t mac[6], uint32_t *ip)
{
    lwip_sim_note(netif);
    int i = srv_find(netif);
    if (i < 0 || mac[0] != 0xAA) return -ENOENT;
    *ip = fsrv[i].first;
    return 0;
}

/* ---- the fake links --------------------------------------------------------------------------- */

typedef struct {
    int    tx_calls;
    size_t tx_bytes;
    int    tx_rc;
    int    h;
} link_t;

static int link_tx(void *ctx, const uint8_t *frame, size_t len)
{
    (void)frame;
    link_t *l = ctx;
    l->tx_calls++;
    l->tx_bytes += len;
    return l->tx_rc;
}

static link_t L_wlan, L_ap, L_eth, L_lo;

static struct netif s_loopif = {
    .ip_addr = { 0x0100007f }, .netmask = { 0x000000ff }, .mtu = 65535, .name = { 'l', 'o' },
};
static int    H_wlan, H_ap, H_eth;

static int mklink(link_t *l, const char *name, netdev_type_t type, netdev_method_t method,
                  uint32_t metric, unsigned flags, uint8_t mac_last)
{
    netdev_desc_t d = {
        .name = name, .type = type, .mtu = 1500, .flags = flags,
        .method = method, .metric = metric, .tx = link_tx, .ctx = l,
        .mac = { 0x02, 0, 0, 0, 0, mac_last },
    };
    l->h = netdev_register(&d);
    return l->h;
}

static struct netif *nif_of(int h) { return netdev_netif(h); }

static netdev_info_t info_of(int h)
{
    netdev_info_t in;
    CHECK_INT(netdev_info(h, &in), 0);
    return in;
}

/* Every interface back to: no carrier, no address, no server, its registered metric. */
static void quiesce(void)
{
    static const uint32_t metric[3] = { 600, 700, 100 };
    const int hs[3] = { H_wlan, H_ap, H_eth };
    for (int i = 0; i < 3; i++) {
        netdev_dhcps_stop(hs[i]);
        netdev_set_carrier(hs[i], false);
        netdev_set_method(hs[i], NETDEV_ADDR_NONE);
        netdev_set_metric(hs[i], metric[i]);
    }
    L_wlan.tx_rc = L_ap.tx_rc = L_eth.tx_rc = 0;
}

static void bring_up(int h, uint32_t ip, uint32_t gw)
{
    CHECK_INT(netdev_set_addr(h, ip, MASK24), 0);
    CHECK_INT(netdev_set_gateway(h, gw), 0);
    CHECK_INT(netdev_set_carrier(h, true), 0);
}

/* ---- AC9, first half: no interface registered yet ----------------------------------------------- */

static void test_wait_with_no_interface(void)
{
    uint32_t t0 = osal_uptime_ms();
    CHECK_INT(duneos_netif_wait_ip(5000), -1);
    CHECK(osal_uptime_ms() - t0 < 100);
}

/* ---- AC3 ------------------------------------------------------------------------------------- */

static void test_enumeration(void)
{
    CHECK(!duneos_net_stack_up());
    CHECK_INT(netdev_loopback_register(), -ENODEV);
    CHECK_INT(netdev_count(), 0);
    lwip_sim.loopif = &s_loopif;
    CHECK_INT(netdev_stack_start(), 0);
    CHECK_INT(netdev_count(), 1);
    CHECK(duneos_net_stack_up());
    CHECK_INT(netdev_stack_start(), 0);

    H_wlan = mklink(&L_wlan, "wlan0", NETDEV_WIFI_STA, NETDEV_ADDR_DHCP, 600, 0, 1);
    H_ap   = mklink(&L_ap, "ap0", NETDEV_WIFI_AP, NETDEV_ADDR_NONE, 700, NETDEV_F_TRANSIENT, 2);
    H_eth  = mklink(&L_eth, "eth0", NETDEV_ETHERNET, NETDEV_ADDR_NONE, 100, 0, 3);
    CHECK(H_wlan >= 0 && H_ap >= 0 && H_eth >= 0);
    CHECK(H_wlan != H_ap && H_ap != H_eth && H_wlan != H_eth);
    CHECK_INT(netdev_count(), 4);

    struct duneos_ifaddrs *list = NULL;
    CHECK_INT(duneos_getifaddrs(&list), 0);
    const char *want[3] = { "wlan0", "ap0", "eth0" };
    int n = 0, total = 0;
    unsigned flags[3] = { 0 }, lo_flags = 0;
    int idx[3] = { 0 };
    for (struct duneos_ifaddrs *e = list; e; e = e->ifa_next) {
        total++;
        if (strcmp(e->ifa_name, "lo") == 0) {
            lo_flags = e->ifa_flags;
            CHECK(e->ifa_addr != NULL);
            continue;
        }
        if (n < 3) {
            CHECK_STR(e->ifa_name, want[n]);
            flags[n] = e->ifa_flags;
            idx[n]   = (int)duneos_if_nametoindex(e->ifa_name);
            CHECK(e->ifa_addr == NULL);
            CHECK(e->ifa_data != NULL);
        }
        n++;
    }
    CHECK_INT(n, 3);
    CHECK_INT(total, 4);
    CHECK_INT(lo_flags & (DUNEOS_IFF_UP | DUNEOS_IFF_RUNNING | DUNEOS_IFF_LOOPBACK),
              DUNEOS_IFF_UP | DUNEOS_IFF_RUNNING | DUNEOS_IFF_LOOPBACK);
    CHECK(idx[0] != idx[1] && idx[1] != idx[2] && idx[0] != idx[2]);
    CHECK(idx[0] > 0 && idx[1] > 0 && idx[2] > 0);

    /* wlan0 and eth0 are in the stack, without carrier; ap0 is listed but not up. */
    CHECK((flags[0] & DUNEOS_IFF_UP) && !(flags[0] & DUNEOS_IFF_RUNNING));
    CHECK(!(flags[1] & (DUNEOS_IFF_UP | DUNEOS_IFF_RUNNING)));
    CHECK((flags[2] & DUNEOS_IFF_UP) && !(flags[2] & DUNEOS_IFF_RUNNING));
    for (int i = 0; i < 3; i++)
        CHECK((flags[i] & (DUNEOS_IFF_BROADCAST | DUNEOS_IFF_MULTICAST)) ==
              (DUNEOS_IFF_BROADCAST | DUNEOS_IFF_MULTICAST));
    duneos_freeifaddrs(list);

    char name[DUNEOS_IF_NAMESIZE];
    unsigned ap_idx = duneos_if_nametoindex("ap0");
    CHECK(ap_idx != 0);
    CHECK(duneos_if_indextoname(ap_idx, name) == name);
    CHECK_STR(name, "ap0");
    CHECK_INT(duneos_if_nametoindex("nope0"), 0);
    errno = 0;
    CHECK(duneos_if_indextoname(99, name) == NULL);
    CHECK_INT(errno, ENXIO);

    CHECK_INT(mklink(&L_wlan, "wlan0", NETDEV_WIFI_STA, NETDEV_ADDR_NONE, 1, 0, 9), -EEXIST);
    CHECK_INT(mklink(&L_lo, "ppp0", NETDEV_PPP, NETDEV_ADDR_NONE, 0, 0, 0), -ENOSPC);
    CHECK_INT(netdev_count(), NETDEV_MAX);
}

/* ---- AC4 ------------------------------------------------------------------------------------- */

static void test_default_by_metric(void)
{
    quiesce();
    CHECK_INT(netdev_default(NULL), -ENOENT);
    CHECK_INT(netdev_set_method(H_wlan, NETDEV_ADDR_DHCP), 0);
    CHECK_INT(netdev_set_carrier(H_wlan, true), 0);
    lwip_sim_bind(nif_of(H_wlan), IP4(192, 168, 1, 50), MASK24, IP4(192, 168, 1, 1));
    uint32_t gw = 0;
    CHECK_INT(netdev_default(&gw), H_wlan);
    CHECK_INT(gw, IP4(192, 168, 1, 1));
    CHECK(lwip_sim.default_nif == nif_of(H_wlan));

    bring_up(H_eth, IP4(10, 0, 0, 2), IP4(10, 0, 0, 1));
    CHECK_INT(netdev_default(&gw), H_eth);
    CHECK_INT(gw, IP4(10, 0, 0, 1));
    CHECK(lwip_sim.default_nif == nif_of(H_eth));

    CHECK_INT(netdev_set_carrier(H_eth, false), 0);
    CHECK_INT(netdev_default(NULL), H_wlan);
    CHECK(lwip_sim.default_nif == nif_of(H_wlan));

    CHECK_INT(netdev_set_carrier(H_eth, true), 0);
    CHECK_INT(netdev_default(NULL), H_eth);
    CHECK(lwip_sim.default_nif == nif_of(H_eth));

    /* No gateway: never the default, whatever its metric. */
    CHECK_INT(netdev_set_gateway(H_eth, 0), 0);
    CHECK_INT(netdev_default(NULL), H_wlan);
    CHECK(lwip_sim.default_nif == nif_of(H_wlan));
    CHECK_INT(netdev_set_gateway(H_eth, IP4(10, 0, 0, 1)), 0);
    CHECK_INT(netdev_default(NULL), H_eth);

    /* Equal metrics: the earliest registered. */
    CHECK_INT(netdev_set_metric(H_eth, 600), 0);
    CHECK_INT(netdev_default(NULL), H_wlan);
    CHECK_INT(netdev_set_metric(H_eth, 599), 0);
    CHECK_INT(netdev_default(NULL), H_eth);

    /* The metric reads back. */
    CHECK_INT(info_of(H_eth).metric, 599);

    /* The last route goes: the stack's default goes with it. */
    CHECK_INT(netdev_set_carrier(H_eth, false), 0);
    CHECK_INT(netdev_set_carrier(H_wlan, false), 0);
    CHECK_INT(netdev_default(NULL), -ENOENT);
    CHECK(lwip_sim.default_nif == NULL);
    quiesce();
}

/* ---- AC5 ------------------------------------------------------------------------------------- */

static void test_methods(void)
{
    quiesce();

    CHECK_INT(netdev_set_method(H_wlan, NETDEV_ADDR_DHCP), 0);
    int starts = lwip_sim.dhcp_starts, stops = lwip_sim.dhcp_stops;
    CHECK_INT(netdev_set_carrier(H_wlan, true), 0);
    CHECK_INT(lwip_sim.dhcp_starts, starts + 1);
    CHECK_INT(lwip_sim.dhcp_stops, stops);
    CHECK_INT(netdev_set_carrier(H_wlan, true), 0);
    CHECK_INT(lwip_sim.dhcp_starts, starts + 1);
    CHECK_INT(netdev_set_carrier(H_wlan, false), 0);
    CHECK_INT(lwip_sim.dhcp_stops, stops + 1);
    CHECK_INT(info_of(H_wlan).method, NETDEV_ADDR_DHCP);

    /* dhcp to static while the client runs: it is stopped, nothing new starts. */
    CHECK_INT(netdev_set_carrier(H_wlan, true), 0);
    starts = lwip_sim.dhcp_starts;
    stops  = lwip_sim.dhcp_stops;
    CHECK_INT(netdev_set_addr(H_wlan, IP4(192, 168, 7, 9), MASK24), 0);
    CHECK_INT(netdev_set_gateway(H_wlan, IP4(192, 168, 7, 1)), 0);
    CHECK_INT(lwip_sim.dhcp_stops, stops + 1);
    CHECK_INT(lwip_sim.dhcp_starts, starts);
    netdev_info_t in = info_of(H_wlan);
    CHECK_INT(in.method, NETDEV_ADDR_STATIC);
    CHECK_INT(in.ip, IP4(192, 168, 7, 9));
    CHECK_INT(in.mask, MASK24);
    CHECK_INT(in.gw, IP4(192, 168, 7, 1));
    CHECK_INT(nif_of(H_wlan)->ip_addr.addr, IP4(192, 168, 7, 9));
    CHECK_INT(nif_of(H_wlan)->netmask.addr, MASK24);
    CHECK_INT(nif_of(H_wlan)->gw.addr, IP4(192, 168, 7, 1));

    CHECK_INT(netdev_set_carrier(H_wlan, false), 0);
    CHECK_INT(netdev_set_carrier(H_wlan, true), 0);
    CHECK_INT(lwip_sim.dhcp_starts, starts);

    /* none clears the address. */
    CHECK_INT(netdev_set_method(H_wlan, NETDEV_ADDR_NONE), 0);
    in = info_of(H_wlan);
    CHECK_INT(in.ip, 0);
    CHECK_INT(in.gw, 0);
    CHECK_INT(nif_of(H_wlan)->ip_addr.addr, 0);
    CHECK_INT(lwip_sim.dhcp_starts, starts);

    CHECK_INT(netdev_set_method(H_wlan, NETDEV_ADDR_STATIC), -EINVAL);
    CHECK_INT(netdev_set_method(H_wlan, (netdev_method_t)7), -EINVAL);
    quiesce();
}

/* ---- AC6 ------------------------------------------------------------------------------------- */

static void test_dhcp_server_per_interface(void)
{
    quiesce();
    bring_up(H_eth, IP4(10, 0, 0, 1), 0);
    bring_up(H_ap, IP4(192, 168, 4, 1), 0);
    CHECK_INT(srv_count(), 0);

    CHECK_INT(netdev_dhcps_start(H_ap, IP4(192, 168, 4, 2), IP4(192, 168, 4, 9), false), 0);
    CHECK_INT(netdev_dhcps_start(H_eth, IP4(10, 0, 0, 20), IP4(10, 0, 0, 30), true), 0);
    CHECK_INT(srv_count(), 2);
    int a = srv_find(nif_of(H_ap)), e = srv_find(nif_of(H_eth));
    CHECK(a >= 0 && e >= 0);
    CHECK_INT(fsrv[a].first, IP4(192, 168, 4, 2));
    CHECK_INT(fsrv[a].last, IP4(192, 168, 4, 9));
    CHECK_INT(fsrv[e].first, IP4(10, 0, 0, 20));
    CHECK_INT(fsrv[e].last, IP4(10, 0, 0, 30));

    /* The router option goes only where it was asked for. */
    CHECK_INT(fsrv[a].flags & HAL_LWIP_DHCPS_ROUTER, 0);
    CHECK_INT(fsrv[e].flags & HAL_LWIP_DHCPS_ROUTER, HAL_LWIP_DHCPS_ROUTER);
    CHECK_INT(fsrv[a].ip, IP4(192, 168, 4, 1));

    CHECK_INT(netdev_dhcps_start(H_ap, IP4(192, 168, 4, 3), IP4(192, 168, 4, 4), false), -EBUSY);

    uint32_t leased = 0;
    const uint8_t mac[6] = { 0xAA, 1, 2, 3, 4, 5 };
    CHECK_INT(netdev_dhcps_lease(H_eth, mac, &leased), 0);
    CHECK_INT(leased, IP4(10, 0, 0, 20));

    CHECK_INT(netdev_dhcps_stop(H_ap), 0);
    CHECK_INT(srv_count(), 1);
    CHECK(srv_find(nif_of(H_eth)) >= 0);
    CHECK_INT(netdev_dhcps_lease(H_ap, mac, &leased), -ENOENT);
    CHECK_INT(netdev_dhcps_lease(H_eth, mac, &leased), 0);
    CHECK_INT(netdev_dhcps_stop(H_eth), 0);
    CHECK_INT(srv_count(), 0);

    /* A pool outside the subnet, or holding the interface's own, network or broadcast address. */
    CHECK_INT(netdev_dhcps_start(H_eth, IP4(10, 0, 1, 5), IP4(10, 0, 1, 9), false), -EINVAL);
    CHECK_INT(netdev_dhcps_start(H_eth, IP4(10, 0, 0, 200), IP4(10, 0, 1, 9), false), -EINVAL);
    CHECK_INT(netdev_dhcps_start(H_eth, IP4(10, 0, 0, 1), IP4(10, 0, 0, 5), false), -EINVAL);
    CHECK_INT(netdev_dhcps_start(H_eth, IP4(10, 0, 0, 0), IP4(10, 0, 0, 5), false), -EINVAL);
    CHECK_INT(netdev_dhcps_start(H_eth, IP4(10, 0, 0, 250), IP4(10, 0, 0, 255), false), -EINVAL);
    CHECK_INT(netdev_dhcps_start(H_eth, IP4(10, 0, 0, 9), IP4(10, 0, 0, 5), false), -EINVAL);
    CHECK_INT(srv_count(), 0);

    /* The address cannot move under a running server. */
    CHECK_INT(netdev_dhcps_start(H_eth, IP4(10, 0, 0, 20), IP4(10, 0, 0, 30), false), 0);
    CHECK_INT(netdev_set_addr(H_eth, IP4(10, 0, 5, 1), MASK24), -EBUSY);

    /* A configured server survives carrier loss and serves again when it returns. */
    CHECK_INT(netdev_set_carrier(H_eth, false), 0);
    CHECK_INT(srv_count(), 0);
    CHECK(info_of(H_eth).dhcps);
    CHECK_INT(netdev_set_carrier(H_eth, true), 0);
    CHECK_INT(srv_count(), 1);
    quiesce();
}

/* ---- AC7 ------------------------------------------------------------------------------------- */

static void test_statistics(void)
{
    quiesce();
    bring_up(H_eth, IP4(10, 0, 0, 2), IP4(10, 0, 0, 1));
    struct duneos_if_stats before = info_of(H_eth).stats;

    uint8_t frame[100];
    memset(frame, 0x5a, sizeof(frame));
    size_t rx_total = 0, tx_total = 0;
    const int N = 7;
    for (int i = 0; i < N; i++) {
        size_t len = 40 + (size_t)i * 10;
        CHECK_INT(netdev_rx(H_eth, frame, len), 0);
        rx_total += len;

        struct pbuf p = { NULL, frame, (u16_t)(len + 5), (u16_t)(len + 5) };
        CHECK_INT(nif_of(H_eth)->linkoutput(nif_of(H_eth), &p), ERR_OK);
        tx_total += len + 5;
    }
    struct duneos_if_stats after = info_of(H_eth).stats;
    CHECK_INT(after.rx_packets - before.rx_packets, N);
    CHECK_INT(after.tx_packets - before.tx_packets, N);
    CHECK_INT(after.rx_bytes - before.rx_bytes, rx_total);
    CHECK_INT(after.tx_bytes - before.tx_bytes, tx_total);
    CHECK_INT(after.tx_errors, before.tx_errors);

    L_eth.tx_rc = -EIO;
    struct pbuf p = { NULL, frame, 60, 60 };
    CHECK(nif_of(H_eth)->linkoutput(nif_of(H_eth), &p) != ERR_OK);
    struct duneos_if_stats refused = info_of(H_eth).stats;
    CHECK_INT(refused.tx_errors - after.tx_errors, 1);
    CHECK_INT(refused.tx_packets, after.tx_packets);

    CHECK_INT(netdev_rx(H_eth, NULL, 10), -EINVAL);
    CHECK_INT(info_of(H_eth).stats.rx_errors - after.rx_errors, 1);
    CHECK_INT(netdev_rx(H_ap, frame, 10), -ENETDOWN);
    CHECK_INT(netdev_rx(42, frame, 10), -ENODEV);
    quiesce();
}

/* ---- AC8 ------------------------------------------------------------------------------------- */

static void test_subnet_overlap(void)
{
    quiesce();
    CHECK_INT(netdev_set_addr(H_wlan, IP4(192, 168, 4, 77), MASK24), 0);
    CHECK_INT(netdev_set_addr(H_ap, IP4(192, 168, 4, 1), MASK24), -EADDRINUSE);
    CHECK_INT(info_of(H_ap).ip, 0);
    CHECK_INT(netdev_set_addr(H_eth, IP4(192, 168, 0, 1), IP4(255, 255, 0, 0)), -EADDRINUSE);
    CHECK_INT(netdev_set_addr(H_eth, IP4(192, 168, 5, 1), MASK24), 0);
    CHECK_INT(netdev_set_addr(H_wlan, IP4(192, 168, 5, 9), MASK24), -EADDRINUSE);
    /* An interface may be set again to its own subnet. */
    CHECK_INT(netdev_set_addr(H_wlan, IP4(192, 168, 4, 78), MASK24), 0);
    CHECK_INT(netdev_set_addr(H_eth, IP4(10, 0, 0, 1), IP4(255, 0, 255, 0)), -EINVAL);
    quiesce();
}

/* ---- AC9, second half ------------------------------------------------------------------------- */

static void *wait_thread(void *out)
{
    *(int *)out = duneos_netif_wait_ip(3000);
    return NULL;
}

static void test_wait(void)
{
    quiesce();
    CHECK_INT(duneos_netif_wait_ip(10), -1);

    bring_up(H_ap, IP4(192, 168, 4, 1), 0);
    CHECK_INT(duneos_netif_wait_ip(10), -1);

    pthread_t t;
    int rc = 99;
    pthread_create(&t, NULL, wait_thread, &rc);
    struct timespec ts = { 0, 50 * 1000 * 1000 };
    nanosleep(&ts, NULL);
    bring_up(H_eth, IP4(10, 0, 0, 2), IP4(10, 0, 0, 1));
    pthread_join(t, NULL);
    CHECK_INT(rc, 0);
    CHECK_INT(duneos_netif_wait_ip(10), 0);

    CHECK_INT(netdev_set_carrier(H_eth, false), 0);
    CHECK_INT(duneos_netif_wait_ip(10), -1);
    quiesce();
}

/* ---- AC16 ------------------------------------------------------------------------------------ */

#define STACK_BYTES (256u * 1024u)
static char s_stack[STACK_BYTES] __attribute__((aligned(4096)));

static int run_on_test_stack(void *(*fn)(void *), void *arg)
{
    pthread_attr_t at;
    pthread_attr_init(&at);
    if (pthread_attr_setstack(&at, s_stack, sizeof(s_stack)) != 0) return -1;
    pthread_t t;
    if (pthread_create(&t, &at, fn, arg) != 0) return -1;
    pthread_join(t, NULL);
    pthread_attr_destroy(&at);
    return 0;
}

static void nop_on_tcpip(void *arg)
{
    (*(int *)arg)++;
}

static int g_nop_runs;

static void *every_entry(void *unused)
{
    (void)unused;
    uint8_t frame[64] = { 0 };
    uint8_t mac[6] = { 0xAA, 0, 0, 0, 0, 0 };
    uint32_t leased;
    netdev_info_t in;

    netdev_set_method(H_eth, NETDEV_ADDR_NONE);
    netdev_set_addr(H_eth, IP4(10, 0, 0, 3), MASK24);
    netdev_set_gateway(H_eth, IP4(10, 0, 0, 1));
    netdev_set_metric(H_eth, 90);
    netdev_set_carrier(H_eth, true);
    netdev_dhcps_start(H_eth, IP4(10, 0, 0, 20), IP4(10, 0, 0, 30), true);
    netdev_dhcps_lease(H_eth, mac, &leased);
    netdev_rx(H_eth, frame, sizeof(frame));
    netdev_info(H_eth, &in);
    netdev_default(&leased);
    netdev_call(nop_on_tcpip, &g_nop_runs);

    netdev_set_carrier(H_ap, true);
    netdev_set_addr(H_ap, IP4(192, 168, 4, 1), MASK24);
    netdev_dhcps_start(H_ap, IP4(192, 168, 4, 2), IP4(192, 168, 4, 9), false);
    netdev_set_carrier(H_ap, false);
    netdev_dhcps_stop(H_ap);

    netdev_set_method(H_wlan, NETDEV_ADDR_DHCP);
    netdev_set_carrier(H_wlan, true);
    netdev_set_carrier(H_wlan, false);

    struct duneos_ifreq r;
    memset(&r, 0, sizeof(r));
    memcpy(r.ifr_name, "eth0", 5);
    netdev_ioctl(DUNEOS_SIOCGIFADDR, &r);
    r.u.ivalue = 120;
    netdev_ioctl(DUNEOS_SIOCSIFMETRIC, &r);
    r.u.dhcps.first = IP4(10, 0, 0, 40);
    r.u.dhcps.last  = IP4(10, 0, 0, 50);
    netdev_ioctl(DUNEOS_SIOCSDHCPSTART, &r);
    netdev_ioctl(DUNEOS_SIOCSDHCPSTOP, &r);

    netdev_dhcps_stop(H_eth);
    netdev_set_carrier(H_eth, false);
    return NULL;
}

static void test_no_caller_memory_reaches_lwip(void)
{
    quiesce();
    lwip_sim.nseen = 0;
    lwip_sim.api_calls = 0;
    int callbacks = lwip_sim.callbacks;

    CHECK_INT(run_on_test_stack(every_entry, NULL), 0);

    CHECK(lwip_sim.callbacks > callbacks);
    CHECK(lwip_sim.nseen > 20);
    CHECK(!lwip_sim_saw_within(s_stack, sizeof(s_stack)));
    CHECK_INT(lwip_sim.api_calls, 0);
    CHECK_INT(g_nop_runs, 1);
    quiesce();
}

/* ---- AC17 ------------------------------------------------------------------------------------ */

static volatile int g_call_rc;
static volatile uint32_t g_call_ms;

static void *timed_set_metric(void *arg)
{
    struct timespec a, b;
    clock_gettime(CLOCK_MONOTONIC, &a);
    g_call_rc = netdev_set_metric(*(int *)arg, 333);
    clock_gettime(CLOCK_MONOTONIC, &b);
    g_call_ms = (uint32_t)((b.tv_sec - a.tv_sec) * 1000 + (b.tv_nsec - a.tv_nsec) / 1000000);
    return NULL;
}

static void test_abandoned_request(void)
{
    quiesce();

    /* 1, 2: the TCP/IP side does not answer; the caller's wait ends in ETIMEDOUT. */
    lwip_sim.defer = true;
    memset(s_stack, 0, sizeof(s_stack));
    CHECK_INT(run_on_test_stack(timed_set_metric, &H_eth), 0);
    CHECK_INT(g_call_rc, -ETIMEDOUT);
    CHECK(g_call_ms < NETDEV_CALL_TIMEOUT_MS + 300);
    CHECK(g_call_ms >= NETDEV_CALL_TIMEOUT_MS - 20);
    CHECK_INT(lwip_sim.nq, 1);

    /* 3: the caller is gone; the request then runs on the TCP/IP side. */
    memset(s_stack, 0xA5, sizeof(s_stack));

    /* 5: a request issued before the completion is refused, and quickly. */
    uint32_t t0 = osal_uptime_ms();
    CHECK_INT(netdev_set_metric(H_eth, 334), -EBUSY);
    CHECK(osal_uptime_ms() - t0 < NETDEV_SLOT_WAIT_MS + 200);
    CHECK_INT(lwip_sim.nq, 1);

    lwip_sim.defer = false;
    CHECK_INT(lwip_sim_run_queued(), 1);

    /* 4: nothing wrote into the dead caller's stack. */
    int intact = 1;
    for (size_t i = 0; i < sizeof(s_stack); i++)
        if ((unsigned char)s_stack[i] != 0xA5) { intact = 0; break; }
    CHECK(intact);

    /* 5: one issued after the completion goes through. */
    CHECK_INT(netdev_set_metric(H_eth, 335), 0);
    CHECK_INT(info_of(H_eth).metric, 335);
    quiesce();
}

/* ---- AC13 ------------------------------------------------------------------------------------ */

static void test_layouts_are_frozen(void)
{
    CHECK_INT(sizeof(struct duneos_if_stats), 32);
    CHECK_INT(offsetof(struct duneos_if_stats, rx_packets), 0);
    CHECK_INT(offsetof(struct duneos_if_stats, tx_packets), 4);
    CHECK_INT(offsetof(struct duneos_if_stats, rx_bytes), 8);
    CHECK_INT(offsetof(struct duneos_if_stats, tx_bytes), 12);
    CHECK_INT(offsetof(struct duneos_if_stats, rx_errors), 16);
    CHECK_INT(offsetof(struct duneos_if_stats, tx_errors), 20);
    CHECK_INT(offsetof(struct duneos_if_stats, rx_dropped), 24);
    CHECK_INT(offsetof(struct duneos_if_stats, tx_dropped), 28);

    CHECK_INT(sizeof(struct duneos_sin), 16);
    CHECK_INT(offsetof(struct duneos_sin, sin_family), 1);
    CHECK_INT(offsetof(struct duneos_sin, sin_addr), 4);

    CHECK_INT(sizeof(struct duneos_ifreq), 32);
    CHECK_INT(offsetof(struct duneos_ifreq, ifr_name), 0);
    CHECK_INT(offsetof(struct duneos_ifreq, u), 16);

    CHECK_INT(offsetof(struct duneos_rtentry, rt_dst), 4);
    CHECK_INT(offsetof(struct duneos_rtentry, rt_gateway), 20);
    CHECK_INT(offsetof(struct duneos_rtentry, rt_genmask), 36);
    CHECK_INT(offsetof(struct duneos_rtentry, rt_flags), 52);

    CHECK_INT(offsetof(struct duneos_ifaddrs, ifa_next), 0);
    CHECK_INT(offsetof(struct duneos_ifaddrs, ifa_name), sizeof(void *));
    CHECK_INT(offsetof(struct duneos_ifaddrs, ifa_flags), 2 * sizeof(void *));
    CHECK_INT(offsetof(struct duneos_ifaddrs, ifa_addr), 3 * sizeof(void *));
    CHECK_INT(offsetof(struct duneos_ifaddrs, ifa_netmask), 4 * sizeof(void *));
    CHECK_INT(offsetof(struct duneos_ifaddrs, ifa_data), 6 * sizeof(void *));
    CHECK_INT(sizeof(struct duneos_ifaddrs), 7 * sizeof(void *));

    /* The target is ILP32: the pointer-carrying structs have these sizes there
     * (socket_abi_freeze.c asserts them at compile time against the real headers). */
    if (sizeof(void *) == 4) {
        CHECK_INT(sizeof(struct duneos_rtentry), 84);
        CHECK_INT(offsetof(struct duneos_rtentry, rt_pad4), 60);
        CHECK_INT(offsetof(struct duneos_rtentry, rt_dev), 68);
        CHECK_INT(sizeof(struct duneos_ifaddrs), 28);
    }
}

/* ---- the lwIP-free parts of the userspace surface -------------------------------------------- */

static void test_ioctl_permissions_and_names(void)
{
    quiesce();
    struct duneos_ifreq r;
    memset(&r, 0, sizeof(r));
    memcpy(r.ifr_name, "nope9", 6);
    CHECK_INT(netdev_ioctl(DUNEOS_SIOCGIFFLAGS, &r), -ENODEV);
    CHECK_INT(netdev_ioctl(0x5421, &r), -ENOTTY);
    CHECK(!netdev_ioctl_claims(0x5421));

    memcpy(r.ifr_name, "eth0", 5);
    g_perms = DUNEOS_PERM_NET;
    g_warns = 0;
    CHECK_INT(netdev_ioctl(DUNEOS_SIOCGIFINDEX, &r), 0);
    CHECK_INT(r.u.ivalue, H_eth + 1);
    CHECK_INT(g_warns, 0);
    r.u.ivalue = 10;
    CHECK_INT(netdev_ioctl(DUNEOS_SIOCSIFMETRIC, &r), -EPERM);
    CHECK_INT(g_warns, 1);
    CHECK_INT(info_of(H_eth).metric, 100);
    g_perms = ~0u;
}

static void test_reap_releases_the_list(void)
{
    struct duneos_ifaddrs *a = NULL, *b = NULL;
    CHECK_INT(duneos_getifaddrs(&a), 0);
    CHECK_INT(duneos_getifaddrs(&b), 0);
    duneos_freeifaddrs(a);
    duneos_freeifaddrs(a);
    int other;
    CHECK_INT(netdev_task_reap(&other), 0);
    CHECK_INT(netdev_task_reap(osal_task_current()), 1);
    CHECK_INT(netdev_task_reap(osal_task_current()), 0);
}

/* ---- a caller deleted between claiming the request slot and posting it ------------------------ */

static void die_in_post(void)
{
    lwip_sim.on_callback = NULL;
    pthread_exit(NULL);
}

static void *dying_set_metric(void *arg)
{
    lwip_sim.on_callback = die_in_post;
    netdev_set_metric(*(int *)arg, 336);
    return NULL;
}

static void test_dead_caller_does_not_wedge_the_slot(void)
{
    quiesce();
    CHECK_INT(run_on_test_stack(dying_set_metric, &H_eth), 0);

    /* The claim is still held: nobody posted it and nobody will. */
    CHECK_INT(netdev_set_metric(H_eth, 337), -EBUSY);

    int other;
    CHECK_INT(netdev_task_reap(&other), 0);
    CHECK_INT(netdev_set_metric(H_eth, 337), -EBUSY);
    CHECK_INT(netdev_task_reap(osal_task_current()), 1);

    CHECK_INT(netdev_set_metric(H_eth, 338), 0);
    CHECK_INT(info_of(H_eth).metric, 338);
    quiesce();
}

/* ---- a DHCP-server start whose caller timed out ----------------------------------------------- */

static void test_timed_out_dhcps_start_is_reconciled(void)
{
    quiesce();
    bring_up(H_eth, IP4(10, 0, 0, 1), 0);
    const uint8_t mac[6] = { 0xAA, 1, 2, 3, 4, 5 };
    uint32_t leased = 0;

    g_srv_timeout = true;
    CHECK_INT(netdev_dhcps_start(H_eth, IP4(10, 0, 0, 20), IP4(10, 0, 0, 30), false), -ETIMEDOUT);
    g_srv_timeout = false;

    /* The abandoned request did start the server; the registry agrees. */
    CHECK_INT(srv_count(), 1);
    CHECK(info_of(H_eth).dhcps);
    CHECK_INT(netdev_dhcps_start(H_eth, IP4(10, 0, 0, 40), IP4(10, 0, 0, 50), false), -EBUSY);
    CHECK_INT(netdev_dhcps_lease(H_eth, mac, &leased), 0);

    CHECK_INT(netdev_dhcps_stop(H_eth), 0);
    CHECK_INT(srv_count(), 0);
    CHECK(!info_of(H_eth).dhcps);
    quiesce();
}

/* ---- lwIP's loopback interface ----------------------------------------------------------------- */

static void test_loopback_is_listed(void)
{
    int h = netdev_find("lo");
    CHECK(h >= 0);
    CHECK_INT(netdev_loopback_register(), -EEXIST);

    netdev_info_t in = info_of(h);
    CHECK_STR(in.name, "lo");
    CHECK_INT(in.flags, DUNEOS_IFF_UP | DUNEOS_IFF_RUNNING | DUNEOS_IFF_LOOPBACK);
    CHECK_INT(in.ip, 0x0100007f);
    CHECK_INT(in.mask, 0x000000ff);

    /* lwIP owns it: nothing of the registry's setters reaches it, and it is never the default. */
    CHECK_INT(netdev_set_addr(h, IP4(10, 9, 9, 1), MASK24), -EOPNOTSUPP);
    CHECK_INT(netdev_set_gateway(h, IP4(10, 9, 9, 2)), -EOPNOTSUPP);
    CHECK_INT(netdev_set_metric(h, 5), -EOPNOTSUPP);
    CHECK_INT(netdev_set_method(h, NETDEV_ADDR_DHCP), -EOPNOTSUPP);
    CHECK_INT(netdev_set_carrier(h, false), -EOPNOTSUPP);
    CHECK_INT(netdev_dhcps_start(h, IP4(127, 0, 0, 5), IP4(127, 0, 0, 9), false), -EOPNOTSUPP);
    CHECK_INT(netdev_dhcps_stop(h), -EOPNOTSUPP);
    CHECK_INT(netdev_rx(h, (const uint8_t *)"x", 1), -EOPNOTSUPP);
    quiesce();
    CHECK_INT(netdev_default(NULL), -ENOENT);

    /* A subnet of 127.0.0.0/8 is taken. */
    CHECK_INT(netdev_set_addr(H_eth, IP4(127, 1, 1, 1), 0x000000ff), -EADDRINUSE);
    CHECK_INT(info_of(H_eth).ip, 0);
}

/* ---- NET-FIX-01: a frame racing the removal of a transient interface ---------------------------- */

static void ap_removed_in_flight(void)
{
    lwip_sim.on_pbuf_alloc = NULL;
    netdev_set_carrier(H_ap, false);
}

static void ap_restarted_in_flight(void)
{
    lwip_sim.on_pbuf_alloc = NULL;
    netdev_set_carrier(H_ap, false);
    netdev_set_carrier(H_ap, true);
}

static void test_rx_races_the_removal_of_a_transient_interface(void)
{
    quiesce();
    const uint8_t frame[64] = { 1 };

    bring_up(H_ap, IP4(192, 168, 4, 1), 0);
    struct duneos_if_stats before = info_of(H_ap).stats;
    int inputs = lwip_sim.inputs, allocs = lwip_sim.pbuf_allocs, frees = lwip_sim.pbuf_frees;
    lwip_sim.on_pbuf_alloc = ap_removed_in_flight;
    CHECK_INT(netdev_rx(H_ap, frame, sizeof(frame)), -ENETDOWN);
    CHECK_INT(lwip_sim.inputs, inputs);
    CHECK_INT(info_of(H_ap).stats.rx_dropped - before.rx_dropped, 1);
    CHECK_INT(info_of(H_ap).stats.rx_packets, before.rx_packets);
    CHECK_INT(lwip_sim.pbuf_allocs - allocs, lwip_sim.pbuf_frees - frees);

    bring_up(H_ap, IP4(192, 168, 4, 1), 0);
    before = info_of(H_ap).stats;
    inputs = lwip_sim.inputs;
    allocs = lwip_sim.pbuf_allocs;
    frees  = lwip_sim.pbuf_frees;
    lwip_sim.on_pbuf_alloc = ap_restarted_in_flight;
    int rc = netdev_rx(H_ap, frame, sizeof(frame));
    CHECK(rc == 0 || rc == -ENETDOWN);
    struct duneos_if_stats after = info_of(H_ap).stats;
    CHECK_INT((lwip_sim.inputs - inputs) + (int)(after.rx_dropped - before.rx_dropped), 1);
    CHECK_INT(lwip_sim.pbuf_allocs - allocs, lwip_sim.pbuf_frees - frees);
    CHECK(lwip_sim.on_pbuf_alloc == NULL);
    quiesce();
}

static volatile int s_rx_in_flight, s_rx_release;

static bool deadline_passed(const struct timespec *start)
{
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    return (now.tv_sec - start->tv_sec) > 5;
}

static void hold_the_frame(void)
{
    lwip_sim.on_pbuf_alloc = NULL;
    __atomic_store_n(&s_rx_in_flight, 1, __ATOMIC_SEQ_CST);
    struct timespec start;
    clock_gettime(CLOCK_MONOTONIC, &start);
    while (!__atomic_load_n(&s_rx_release, __ATOMIC_SEQ_CST) && !deadline_passed(&start)) sched_yield();
}

static void *carrier_dropper(void *arg)
{
    *(int *)arg = netdev_set_carrier(H_ap, false);
    return NULL;
}

static void *concurrent_receiver(void *arg)
{
    *(int *)arg = netdev_rx(H_ap, (const uint8_t[64]){ 1 }, 64);
    return NULL;
}

static void test_a_concurrent_receiver_finishes_before_the_removal_proceeds(void)
{
    quiesce();
    bring_up(H_ap, IP4(192, 168, 4, 1), 0);
    const int warns = g_warns, allocs = lwip_sim.pbuf_allocs, frees = lwip_sim.pbuf_frees;
    int rc = 1, drop_rc = 1;
    pthread_t t, d;
    s_rx_in_flight = 0;
    s_rx_release   = 0;
    lwip_sim.on_pbuf_alloc = hold_the_frame;
    CHECK_INT(pthread_create(&t, NULL, concurrent_receiver, &rc), 0);
    struct timespec start;
    clock_gettime(CLOCK_MONOTONIC, &start);
    while (!__atomic_load_n(&s_rx_in_flight, __ATOMIC_SEQ_CST) && !deadline_passed(&start)) sched_yield();
    CHECK(__atomic_load_n(&s_rx_in_flight, __ATOMIC_SEQ_CST));
    CHECK_INT(pthread_create(&d, NULL, carrier_dropper, &drop_rc), 0);
    const uint8_t probe[64] = { 1 };
    int probe_rc = 0;
    while ((probe_rc = netdev_rx(H_ap, probe, sizeof(probe))) != -ENETDOWN && !deadline_passed(&start))
        sched_yield();
    CHECK_INT(probe_rc, -ENETDOWN);
    __atomic_store_n(&s_rx_release, 1, __ATOMIC_SEQ_CST);
    pthread_join(t, NULL);
    pthread_join(d, NULL);
    CHECK_INT(drop_rc, 0);
    CHECK_INT(rc, -ENETDOWN);
    CHECK_INT(g_warns, warns);
    CHECK_INT(lwip_sim.pbuf_allocs - allocs, lwip_sim.pbuf_frees - frees);
    quiesce();
}

static void test_a_stopped_access_point_takes_no_frame(void)
{
    quiesce();
    const uint8_t frame[64] = { 1 };
    bring_up(H_ap, IP4(192, 168, 4, 1), 0);
    CHECK_INT(netdev_set_carrier(H_ap, false), 0);
    struct duneos_if_stats before = info_of(H_ap).stats;
    int inputs = lwip_sim.inputs, allocs = lwip_sim.pbuf_allocs;
    CHECK_INT(netdev_rx(H_ap, frame, sizeof(frame)), -ENETDOWN);
    CHECK_INT(info_of(H_ap).stats.rx_dropped - before.rx_dropped, 1);
    CHECK_INT(lwip_sim.inputs, inputs);
    CHECK_INT(lwip_sim.pbuf_allocs, allocs);
    quiesce();
}

/* ---- NET-FIX-01: the method switch and the gateway ---------------------------------------------- */

static void test_switch_to_dhcp_removes_the_static_address_at_once(void)
{
    for (int carrier = 0; carrier < 2; carrier++) {
        quiesce();
        CHECK_INT(netdev_set_addr(H_wlan, IP4(192, 168, 7, 9), MASK24), 0);
        CHECK_INT(netdev_set_gateway(H_wlan, IP4(192, 168, 7, 1)), 0);
        if (carrier) CHECK_INT(netdev_set_carrier(H_wlan, true), 0);
        CHECK_INT(nif_of(H_wlan)->ip_addr.addr, IP4(192, 168, 7, 9));

        CHECK_INT(netdev_set_method(H_wlan, NETDEV_ADDR_DHCP), 0);
        CHECK_INT(nif_of(H_wlan)->ip_addr.addr, 0);
        CHECK_INT(nif_of(H_wlan)->gw.addr, 0);
        CHECK_INT(info_of(H_wlan).ip, 0);

        struct duneos_ifreq r;
        memset(&r, 0, sizeof(r));
        memcpy(r.ifr_name, "wlan0", 6);
        CHECK_INT(netdev_ioctl(DUNEOS_SIOCGIFADDR, &r), -EADDRNOTAVAIL);
        struct duneos_ifaddrs *list = NULL;
        CHECK_INT(duneos_getifaddrs(&list), 0);
        for (struct duneos_ifaddrs *a = list; a; a = a->ifa_next)
            if (a->ifa_name && strcmp(a->ifa_name, "wlan0") == 0) CHECK(!a->ifa_addr || a->ifa_addr->sin_addr == 0);
        duneos_freeifaddrs(list);
    }
    quiesce();
}

static void test_an_administrator_gateway_survives_the_lease(void)
{
    quiesce();
    const uint32_t ip = IP4(10, 1, 1, 50), r1 = IP4(10, 1, 1, 1), r2 = IP4(10, 1, 1, 254),
                   g = IP4(10, 1, 1, 2);
    CHECK_INT(netdev_set_method(H_wlan, NETDEV_ADDR_DHCP), 0);
    CHECK_INT(netdev_set_carrier(H_wlan, true), 0);
    lwip_sim_bind(nif_of(H_wlan), ip, MASK24, r1);
    CHECK_INT(info_of(H_wlan).gw, r1);

    CHECK_INT(netdev_set_gateway(H_wlan, g), 0);
    CHECK_INT(info_of(H_wlan).gw, g);
    CHECK_INT(nif_of(H_wlan)->gw.addr, g);

    lwip_sim_bind(nif_of(H_wlan), ip, MASK24, r1);
    CHECK_INT(info_of(H_wlan).gw, g);
    CHECK_INT(nif_of(H_wlan)->gw.addr, g);

    lwip_sim_bind(nif_of(H_wlan), ip, MASK24, r2);
    CHECK_INT(info_of(H_wlan).gw, g);
    CHECK_INT(nif_of(H_wlan)->gw.addr, g);
    uint32_t via = 0;
    CHECK_INT(netdev_default(&via), H_wlan);
    CHECK_INT(via, g);

    CHECK_INT(netdev_set_gateway(H_wlan, 0), 0);
    CHECK_INT(info_of(H_wlan).gw, r2);
    CHECK_INT(nif_of(H_wlan)->gw.addr, r2);

    lwip_sim_bind(nif_of(H_wlan), ip, MASK24, 0);
    CHECK_INT(info_of(H_wlan).gw, 0);
    CHECK_INT(netdev_default(NULL), -ENOENT);
    quiesce();
}

static void test_an_off_link_administrator_gateway_is_dropped(void)
{
    quiesce();
    const uint32_t g = IP4(10, 1, 1, 2);

    CHECK_INT(netdev_set_method(H_wlan, NETDEV_ADDR_DHCP), 0);
    CHECK_INT(netdev_set_carrier(H_wlan, true), 0);
    lwip_sim_bind(nif_of(H_wlan), IP4(10, 1, 1, 50), MASK24, IP4(10, 1, 1, 1));
    CHECK_INT(netdev_set_gateway(H_wlan, g), 0);
    lwip_sim_bind(nif_of(H_wlan), IP4(172, 16, 0, 9), MASK24, IP4(172, 16, 0, 1));
    CHECK_INT(info_of(H_wlan).gw, IP4(172, 16, 0, 1));
    lwip_sim_bind(nif_of(H_wlan), IP4(10, 1, 1, 50), MASK24, IP4(10, 1, 1, 1));
    CHECK_INT(info_of(H_wlan).gw, IP4(10, 1, 1, 1));

    quiesce();
    CHECK_INT(netdev_set_addr(H_eth, IP4(10, 2, 2, 5), MASK24), 0);
    CHECK_INT(netdev_set_gateway(H_eth, IP4(10, 2, 2, 1)), 0);
    CHECK_INT(netdev_set_carrier(H_eth, true), 0);
    CHECK_INT(netdev_set_addr(H_eth, IP4(10, 3, 3, 5), MASK24), 0);
    CHECK_INT(info_of(H_eth).gw, 0);
    CHECK_INT(netdev_default(NULL), -ENOENT);

    CHECK_INT(netdev_set_addr(H_eth, IP4(10, 3, 3, 5), MASK24), 0);
    CHECK_INT(netdev_set_gateway(H_eth, IP4(10, 3, 3, 1)), 0);
    CHECK_INT(info_of(H_eth).gw, IP4(10, 3, 3, 1));
    CHECK_INT(netdev_set_addr(H_eth, 0, 0), 0);
    CHECK_INT(info_of(H_eth).gw, 0);
    CHECK_INT(nif_of(H_eth)->gw.addr, 0);
    quiesce();
}

/* ---- NET-FIX-01: review items ------------------------------------------------------------------- */

static void test_a_netmask_only_change_drops_an_off_link_administrator_gateway(void)
{
    quiesce();
    const uint32_t ip = IP4(10, 1, 1, 50), r1 = IP4(10, 1, 1, 1), g = IP4(10, 1, 1, 200);
    CHECK_INT(netdev_set_method(H_wlan, NETDEV_ADDR_DHCP), 0);
    CHECK_INT(netdev_set_carrier(H_wlan, true), 0);
    lwip_sim_bind(nif_of(H_wlan), ip, MASK24, r1);
    CHECK_INT(netdev_set_gateway(H_wlan, g), 0);
    CHECK_INT(info_of(H_wlan).gw, g);

    nif_of(H_wlan)->netmask.addr = IP4(255, 255, 255, 128);
    lwip_sim_fire(nif_of(H_wlan), LWIP_NSC_IPV4_SETTINGS_CHANGED);
    CHECK_INT(info_of(H_wlan).gw, r1);
    CHECK_INT(nif_of(H_wlan)->gw.addr, r1);
    quiesce();
}

static void test_names_are_checked_for_the_full_length(void)
{
    quiesce();
    /* The name sits at the end of a readable page and the next page cannot be read: a byte the
     * kernel reads without asking the checker is a SIGSEGV here. */
    const long pg = sysconf(_SC_PAGESIZE);
    char *map = mmap(NULL, (size_t)pg * 2, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    CHECK(map != MAP_FAILED);
    CHECK_INT(mprotect(map + pg, (size_t)pg, PROT_NONE), 0);
    g_lo = (uintptr_t)map;
    g_hi = (uintptr_t)map + (uintptr_t)pg;

    struct duneos_rtentry rt;
    memset(&rt, 0, sizeof(rt));
    rt.rt_gateway.sin_addr = IP4(10, 0, 0, 1);

    /* One byte inside the bounds with no NUL in it, the other fifteen outside. */
    char *edge = map + pg - 1;
    *edge = 'x';
    rt.rt_dev = edge;
    g_asked_n = 0;
    CHECK_INT(netdev_ioctl(DUNEOS_SIOCADDRT, &rt), -EFAULT);
    CHECK_INT(duneos_if_nametoindex(edge), 0);
    CHECK(g_asked_n > 0);
    for (int i = 0; i < g_asked_n; i++) CHECK(g_asked[i].hi <= g_hi || g_asked[i].lo >= g_hi);

    /* A short valid name ending at the last byte of the app's memory. */
    char *tail = map + pg - (long)sizeof("eth0");
    memcpy(tail, "eth0", sizeof("eth0"));
    rt.rt_dev = tail;
    CHECK_INT(duneos_if_nametoindex(tail), (unsigned)H_eth + 1);
    CHECK_INT(netdev_set_addr(H_eth, IP4(10, 0, 0, 5), MASK24), 0);
    CHECK_INT(netdev_ioctl(DUNEOS_SIOCADDRT, &rt), 0);
    CHECK_INT(info_of(H_eth).gw_admin, IP4(10, 0, 0, 1));

    /* Sixteen readable bytes with no NUL are not an interface name. */
    char *full = map + pg - DUNEOS_IF_NAMESIZE;
    memset(full, 'a', DUNEOS_IF_NAMESIZE);
    CHECK_INT(duneos_if_nametoindex(full), 0);

    g_lo = 0;
    g_hi = UINTPTR_MAX;
    munmap(map, (size_t)pg * 2);
    quiesce();
}

static void test_delete_route_names_only_the_administrators_gateway(void)
{
    quiesce();
    const uint32_t ip = IP4(10, 1, 1, 50), r1 = IP4(10, 1, 1, 1), g = IP4(10, 1, 1, 2);
    struct duneos_rtentry rt;
    memset(&rt, 0, sizeof(rt));
    rt.rt_gateway.sin_addr = r1;
    rt.rt_dev = "wlan0";

    CHECK_INT(netdev_set_method(H_wlan, NETDEV_ADDR_DHCP), 0);
    CHECK_INT(netdev_set_carrier(H_wlan, true), 0);
    lwip_sim_bind(nif_of(H_wlan), ip, MASK24, r1);
    CHECK_INT(info_of(H_wlan).gw, r1);
    CHECK_INT(info_of(H_wlan).gw_admin, 0);

    CHECK_INT(netdev_ioctl(DUNEOS_SIOCDELRT, &rt), -ESRCH);
    rt.rt_dev = NULL;
    CHECK_INT(netdev_ioctl(DUNEOS_SIOCDELRT, &rt), -ESRCH);
    CHECK_INT(info_of(H_wlan).gw, r1);

    rt.rt_dev = "wlan0";
    CHECK_INT(netdev_set_gateway(H_wlan, g), 0);
    CHECK_INT(netdev_ioctl(DUNEOS_SIOCDELRT, &rt), -ESRCH);
    rt.rt_gateway.sin_addr = g;
    CHECK_INT(netdev_ioctl(DUNEOS_SIOCDELRT, &rt), 0);
    CHECK_INT(info_of(H_wlan).gw, r1);
    quiesce();
}

static void test_a_new_lease_whose_router_is_the_administrators_gateway_forgets_the_old_router(void)
{
    quiesce();
    const uint32_t r1 = IP4(10, 1, 1, 1), g = IP4(10, 1, 1, 2);
    struct duneos_rtentry rt;
    memset(&rt, 0, sizeof(rt));
    rt.rt_gateway.sin_addr = g;
    rt.rt_dev = "wlan0";

    CHECK_INT(netdev_set_method(H_wlan, NETDEV_ADDR_DHCP), 0);
    CHECK_INT(netdev_set_carrier(H_wlan, true), 0);
    lwip_sim_bind(nif_of(H_wlan), IP4(10, 1, 1, 50), MASK24, r1);
    CHECK_INT(netdev_set_gateway(H_wlan, g), 0);
    lwip_sim_bind(nif_of(H_wlan), IP4(10, 1, 1, 60), MASK24, g);
    CHECK_INT(info_of(H_wlan).gw, g);

    CHECK_INT(netdev_ioctl(DUNEOS_SIOCDELRT, &rt), 0);
    CHECK_INT(info_of(H_wlan).gw_admin, 0);
    CHECK_INT(info_of(H_wlan).gw, g);
    CHECK_INT(nif_of(H_wlan)->gw.addr, g);

    lwip_sim_bind(nif_of(H_wlan), IP4(172, 16, 0, 9), MASK24, 0);
    CHECK_INT(info_of(H_wlan).gw, 0);
    quiesce();
}

static void test_dhcps_lease_errnos(void)
{
    const uint8_t mac[6] = { 0xAA, 1, 2, 3, 4, 5 };
    uint32_t ip = 0;
    CHECK_INT(netdev_dhcps_lease(42, mac, &ip), -ENODEV);
    CHECK_INT(netdev_dhcps_lease(-1, mac, &ip), -ENODEV);
    CHECK_INT(netdev_dhcps_lease(H_eth, NULL, &ip), -EINVAL);
    CHECK_INT(netdev_dhcps_lease(H_eth, mac, NULL), -EINVAL);
}


/* ---- NET-RAM-02: a detached or administratively down interface ------------------------------- */

static int g_hook_up = -1, g_hook_calls, g_hook_rc;

static int admin_hook(void *ctx, bool up)
{
    (void)ctx;
    g_hook_calls++;
    g_hook_up = up;
    return g_hook_rc;
}

static void test_a_detached_interface_leaves_the_stack_and_comes_back(void)
{
    quiesce();
    int lo = netdev_find("lo");
    CHECK(info_of(H_wlan).flags & DUNEOS_IFF_UP);

    int removes = lwip_sim.removes, adds = lwip_sim.adds;
    CHECK_INT(netdev_set_attached(H_wlan, false), 0);
    CHECK_INT(lwip_sim.removes, removes + 1);
    CHECK((info_of(H_wlan).flags & DUNEOS_IFF_UP) == 0);
    CHECK_INT(info_of(lo).flags, DUNEOS_IFF_UP | DUNEOS_IFF_RUNNING | DUNEOS_IFF_LOOPBACK);
    CHECK(netdev_find("wlan0") >= 0);
    CHECK_INT(netdev_rx(H_wlan, (const uint8_t *)"x", 1), -ENETDOWN);

    CHECK_INT(netdev_set_attached(H_wlan, true), 0);
    CHECK_INT(lwip_sim.adds, adds + 1);
    CHECK(info_of(H_wlan).flags & DUNEOS_IFF_UP);
    CHECK_INT(netdev_set_attached(lo, false), -EOPNOTSUPP);

    CHECK_INT(netdev_set_carrier(H_ap, true), 0);
    CHECK(info_of(H_ap).flags & DUNEOS_IFF_UP);
    removes = lwip_sim.removes;
    adds = lwip_sim.adds;
    CHECK_INT(netdev_set_attached(H_ap, false), 0);
    CHECK_INT(lwip_sim.removes, removes + 1);
    CHECK((info_of(H_ap).flags & DUNEOS_IFF_UP) == 0);
    CHECK(netdev_find("ap0") >= 0);
    CHECK_INT(info_of(lo).flags, DUNEOS_IFF_UP | DUNEOS_IFF_RUNNING | DUNEOS_IFF_LOOPBACK);

    CHECK_INT(netdev_set_attached(H_ap, true), 0);
    CHECK_INT(lwip_sim.adds, adds + 1);
    CHECK(info_of(H_ap).flags & DUNEOS_IFF_UP);
    CHECK_INT(netdev_set_carrier(H_ap, false), 0);
}

static void test_administrative_down_goes_through_the_link_drivers_hook(void)
{
    quiesce();
    int lo = netdev_find("lo");

    CHECK_INT(netdev_set_admin(lo, false), -EPERM);
    CHECK_INT(netdev_set_admin(H_eth, false), -EOPNOTSUPP);
    CHECK(info_of(H_eth).flags & DUNEOS_IFF_UP);

    CHECK_INT(netdev_set_admin_hook(H_wlan, admin_hook, NULL), 0);
    g_hook_calls = 0;
    CHECK_INT(netdev_set_admin(H_wlan, false), 0);
    CHECK_INT(g_hook_calls, 1);
    CHECK_INT(g_hook_up, 0);
    CHECK((info_of(H_wlan).flags & DUNEOS_IFF_UP) == 0);

    CHECK_INT(netdev_set_attached(H_wlan, false), 0);
    CHECK_INT(netdev_set_attached(H_wlan, true), 0);
    CHECK((info_of(H_wlan).flags & DUNEOS_IFF_UP) == 0);

    CHECK_INT(netdev_set_admin(H_wlan, true), 0);
    CHECK_INT(g_hook_up, 1);
    CHECK(info_of(H_wlan).flags & DUNEOS_IFF_UP);

    g_hook_rc = -EBUSY;
    CHECK_INT(netdev_set_admin(H_wlan, false), -EBUSY);
    CHECK(info_of(H_wlan).flags & DUNEOS_IFF_UP);
    g_hook_rc = 0;
    CHECK_INT(netdev_set_admin_hook(H_wlan, NULL, NULL), 0);
}

static void test_the_flags_ioctl_clears_and_sets_up_through_the_registry(void)
{
    quiesce();
    CHECK_INT(netdev_set_admin_hook(H_wlan, admin_hook, NULL), 0);
    struct duneos_ifreq r;
    memset(&r, 0, sizeof(r));
    memcpy(r.ifr_name, "wlan0", 6);
    r.u.flags = 0;
    CHECK_INT(netdev_ioctl(DUNEOS_SIOCSIFFLAGS, &r), 0);
    CHECK_INT(netdev_ioctl(DUNEOS_SIOCGIFFLAGS, &r), 0);
    CHECK((r.u.flags & DUNEOS_IFF_UP) == 0);
    r.u.flags = DUNEOS_IFF_UP;
    CHECK_INT(netdev_ioctl(DUNEOS_SIOCSIFFLAGS, &r), 0);
    CHECK_INT(netdev_ioctl(DUNEOS_SIOCGIFFLAGS, &r), 0);
    CHECK(r.u.flags & DUNEOS_IFF_UP);

    memset(&r, 0, sizeof(r));
    memcpy(r.ifr_name, "lo", 3);
    CHECK_INT(netdev_ioctl(DUNEOS_SIOCSIFFLAGS, &r), -EPERM);
    CHECK_INT(netdev_set_admin_hook(H_wlan, NULL, NULL), 0);
}

static void test_the_admin_down_flag_follows_the_administrator_and_not_the_radio_release(void)
{
    quiesce();
    CHECK_INT(netdev_set_admin_hook(H_wlan, admin_hook, NULL), 0);
    CHECK((info_of(H_wlan).flags & DUNEOS_IFF_ADMIN_DOWN) == 0);

    CHECK_INT(netdev_set_attached(H_wlan, false), 0);
    CHECK((info_of(H_wlan).flags & DUNEOS_IFF_UP) == 0);
    CHECK((info_of(H_wlan).flags & DUNEOS_IFF_ADMIN_DOWN) == 0);
    CHECK_INT(netdev_set_attached(H_wlan, true), 0);

    CHECK_INT(netdev_set_admin(H_wlan, false), 0);
    CHECK(info_of(H_wlan).flags & DUNEOS_IFF_ADMIN_DOWN);

    struct duneos_ifreq r;
    memset(&r, 0, sizeof(r));
    memcpy(r.ifr_name, "wlan0", 6);
    CHECK_INT(netdev_ioctl(DUNEOS_SIOCGIFFLAGS, &r), 0);
    CHECK(r.u.flags & DUNEOS_IFF_ADMIN_DOWN);
    CHECK((r.u.flags & DUNEOS_IFF_UP) == 0);

    CHECK_INT(netdev_set_attached(H_wlan, false), 0);
    CHECK_INT(netdev_set_attached(H_wlan, true), 0);
    CHECK(info_of(H_wlan).flags & DUNEOS_IFF_ADMIN_DOWN);

    CHECK_INT(netdev_set_admin(H_wlan, true), 0);
    CHECK((info_of(H_wlan).flags & DUNEOS_IFF_ADMIN_DOWN) == 0);
    CHECK_INT(netdev_ioctl(DUNEOS_SIOCGIFFLAGS, &r), 0);
    CHECK((r.u.flags & DUNEOS_IFF_ADMIN_DOWN) == 0);
    CHECK_INT(netdev_set_admin_hook(H_wlan, NULL, NULL), 0);
}

int main(void)
{
    test_wait_with_no_interface();
    test_enumeration();
    test_default_by_metric();
    test_methods();
    test_dhcp_server_per_interface();
    test_statistics();
    test_subnet_overlap();
    test_wait();
    test_no_caller_memory_reaches_lwip();
    test_abandoned_request();
    test_layouts_are_frozen();
    test_ioctl_permissions_and_names();
    test_reap_releases_the_list();
    test_dead_caller_does_not_wedge_the_slot();
    test_timed_out_dhcps_start_is_reconciled();
    test_loopback_is_listed();
    test_rx_races_the_removal_of_a_transient_interface();
    test_a_concurrent_receiver_finishes_before_the_removal_proceeds();
    test_a_stopped_access_point_takes_no_frame();
    test_switch_to_dhcp_removes_the_static_address_at_once();
    test_an_administrator_gateway_survives_the_lease();
    test_an_off_link_administrator_gateway_is_dropped();
    test_a_netmask_only_change_drops_an_off_link_administrator_gateway();
    test_names_are_checked_for_the_full_length();
    test_delete_route_names_only_the_administrators_gateway();
    test_a_new_lease_whose_router_is_the_administrators_gateway_forgets_the_old_router();
    test_dhcps_lease_errnos();
    test_a_detached_interface_leaves_the_stack_and_comes_back();
    test_administrative_down_goes_through_the_link_drivers_hook();
    test_the_flags_ioctl_clears_and_sets_up_through_the_registry();
    test_the_admin_down_flag_follows_the_administrator_and_not_the_radio_release();
    return t_report("test_netdev");
}
