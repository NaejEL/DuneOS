/*
 * eth0 on the interface registry (NET-CORE-02a): eth_netif.c, netdev.c and netdev_ioctl.c as shipped,
 * over the simulated lwIP (stubs/lwip) and a fake Ethernet HAL (stubs/hal_eth_fake.c). Link events,
 * frames and the stack's transmit all go through the HAL seam; the configuration an `ifup` stanza
 * makes goes through the same ioctl entry a socket fd reaches.
 */
#define _GNU_SOURCE
#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "duneos/abi.h"
#include "duneos/hal_lwip.h"
#include "duneos/klog.h"
#include "duneos/net.h"
#include "duneos/net_stack.h"
#include "duneos/netdev.h"
#include "duneos/osal.h"
#include "duneos/supervisor.h"
#include "eth_netif.h"
#include "hal_eth_fake.h"
#include "lwip/lwip_sim.h"
#include "tassert.h"

#define IP4(a, b, c, d) ((uint32_t)(a) | (uint32_t)(b) << 8 | (uint32_t)(c) << 16 | (uint32_t)(d) << 24)
#define MASK24 IP4(255, 255, 255, 0)

bool duneos_supervisor_stop_pending(void) { return false; }
bool duneos_supervisor_signal_point(void) { return false; }
void duneos_supervisor_io_enter(void) {}
void duneos_supervisor_io_leave(void) {}

void klog_write(char level, const char *tag, const char *fmt, ...)
{
    (void)level; (void)tag; (void)fmt;
}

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

/* The descriptor eth_netif.c hands the registry, seen before the registry reads it. */
int __real_netdev_register(const netdev_desc_t *d);
static unsigned s_registered_flags = ~0u;

int __wrap_netdev_register(const netdev_desc_t *d)
{
    if (strcmp(d->name, "eth0") == 0) s_registered_flags = d->flags;
    return __real_netdev_register(d);
}

/* ---- a second link, for the default route ------------------------------------------------------- */

static int wlan_tx(void *ctx, const uint8_t *f, size_t n)
{
    (void)ctx; (void)f; (void)n;
    return 0;
}

static struct netif s_loopif = {
    .ip_addr = { 0x0100007f }, .netmask = { 0x000000ff }, .mtu = 65535, .name = { 'l', 'o' },
};

static int H_eth = -1, H_wlan = -1;

/* ---- helpers --------------------------------------------------------------------------------- */

static netdev_info_t info_of(int h)
{
    netdev_info_t in;
    CHECK_INT(netdev_info(h, &in), 0);
    return in;
}

static struct duneos_ifreq named(const char *name)
{
    struct duneos_ifreq r;
    memset(&r, 0, sizeof(r));
    snprintf(r.ifr_name, sizeof(r.ifr_name), "%s", name);
    return r;
}

static int sioc(int cmd, struct duneos_ifreq *r)
{
    return netdev_ioctl(cmd, r);
}

static void set_in(struct duneos_ifreq *r, uint32_t addr)
{
    r->u.in.sin_family = 2;
    r->u.in.sin_addr   = addr;
}

static int add_default_route(uint32_t gw)
{
    struct duneos_rtentry rt;
    memset(&rt, 0, sizeof(rt));
    rt.rt_gateway.sin_family = 2;
    rt.rt_gateway.sin_addr   = gw;
    rt.rt_flags              = DUNEOS_RTF_UP | DUNEOS_RTF_GATEWAY;
    return netdev_ioctl(DUNEOS_SIOCADDRT, &rt);
}

static uint32_t read_in(int cmd)
{
    struct duneos_ifreq r = named("eth0");
    CHECK_INT(sioc(cmd, &r), 0);
    return r.u.in.sin_addr;
}

static int read_int(int cmd)
{
    struct duneos_ifreq r = named("eth0");
    CHECK_INT(sioc(cmd, &r), 0);
    return r.u.ivalue;
}

static void link_up(void)
{
    hal_eth_fake_link(true, 100, true);
}

static void link_down(void)
{
    hal_eth_fake_link(false, 0, false);
}

/* The lease the DHCP client would bind once the link is up. */
static void lease(uint32_t ip, uint32_t mask, uint32_t gw)
{
    lwip_sim_bind(netdev_netif(H_eth), ip, mask, gw);
}

/* ---- AC6 --------------------------------------------------------------------------------------- */

static void test_eth0_registers_non_transient_with_kernel_defaults(void)
{
    hal_eth_fake_reset();
    lwip_sim_reset();
    lwip_sim.loopif = &s_loopif;
    CHECK_INT(eth_netif_attach(), 0);
    CHECK_INT(eth_netif_attach(), -EEXIST);

    H_eth = netdev_find("eth0");
    CHECK(H_eth >= 0);
    netdev_info_t in = info_of(H_eth);
    CHECK_INT(in.type, NETDEV_ETHERNET);
    CHECK_INT(in.method, NETDEV_ADDR_DHCP);
    CHECK_INT(in.metric, 100);
    CHECK_INT(in.mtu, 1500);
    CHECK_INT(memcmp(in.mac, hal_eth_fake.mac, 6), 0);
    CHECK(!in.carrier);
    CHECK(!(s_registered_flags & NETDEV_F_TRANSIENT));
    /* Not transient: the lwIP interface exists before any carrier. */
    CHECK(in.flags & DUNEOS_IFF_UP);
    CHECK(!(in.flags & DUNEOS_IFF_RUNNING));
    CHECK(netdev_netif(H_eth) != NULL);
    CHECK_INT(lwip_sim.adds, 1);

    struct duneos_ifaddrs *list = NULL;
    CHECK_INT(duneos_getifaddrs(&list), 0);
    bool seen = false;
    for (struct duneos_ifaddrs *e = list; e; e = e->ifa_next) {
        if (strcmp(e->ifa_name, "eth0") != 0) continue;
        seen = true;
        CHECK(e->ifa_flags & DUNEOS_IFF_UP);
        CHECK(!(e->ifa_flags & DUNEOS_IFF_RUNNING));
    }
    CHECK(seen);
    duneos_freeifaddrs(list);
}

static void test_a_link_event_moves_carrier_and_the_dhcp_client_only(void)
{
    const int count   = netdev_count();
    const int index   = info_of(H_eth).index;
    const int starts  = lwip_sim.dhcp_starts;
    const int stops   = lwip_sim.dhcp_stops;
    const int removes = lwip_sim.removes;

    link_up();
    netdev_info_t in = info_of(H_eth);
    CHECK(in.flags & DUNEOS_IFF_RUNNING);
    CHECK(in.carrier);
    CHECK_INT(lwip_sim.dhcp_starts, starts + 1);

    lease(IP4(192, 168, 1, 50), MASK24, IP4(192, 168, 1, 1));
    CHECK_INT(info_of(H_eth).ip, IP4(192, 168, 1, 50));

    link_down();
    in = info_of(H_eth);
    CHECK(!(in.flags & DUNEOS_IFF_RUNNING));
    CHECK(!in.carrier);
    CHECK_INT(lwip_sim.dhcp_stops, stops + 1);
    CHECK_INT(in.ip, 0);
    CHECK_INT(in.index, index);
    CHECK_INT(netdev_count(), count);
    CHECK_INT(lwip_sim.removes, removes);
    CHECK(netdev_netif(H_eth) != NULL);
    CHECK(in.flags & DUNEOS_IFF_UP);
}

static void test_frames_in_and_out_are_counted(void)
{
    uint8_t frame[60];
    memset(frame, 0xA5, sizeof(frame));
    netdev_info_t before = info_of(H_eth);
    hal_eth_fake_rx(frame, sizeof(frame));
    netdev_info_t after = info_of(H_eth);
    CHECK_INT(after.stats.rx_packets, before.stats.rx_packets + 1);
    CHECK_INT(after.stats.rx_bytes, before.stats.rx_bytes + sizeof(frame));

    uint8_t out[42];
    memset(out, 0x3C, sizeof(out));
    struct pbuf p = { .payload = out, .len = sizeof(out), .tot_len = sizeof(out) };
    struct netif *nif = netdev_netif(H_eth);
    CHECK_INT(nif->linkoutput(nif, &p), ERR_OK);
    CHECK_INT(hal_eth_fake.tx_calls, 1);
    CHECK_INT(hal_eth_fake.tx_bytes, sizeof(out));
    CHECK_INT(hal_eth_fake.tx_last[0], 0x3C);
    netdev_info_t sent = info_of(H_eth);
    CHECK_INT(sent.stats.tx_packets, after.stats.tx_packets + 1);
    CHECK_INT(sent.stats.tx_bytes, after.stats.tx_bytes + sizeof(out));
}

static uint8_t s_got[1514];
static size_t  s_got_len;
static int     s_got_type = -1;

struct pbuf *__real_pbuf_alloc(int layer, u16_t length, pbuf_type type);
struct pbuf *__wrap_pbuf_alloc(int layer, u16_t length, pbuf_type type)
{
    s_got_type = type;
    return __real_pbuf_alloc(layer, length, type);
}

err_t __real_tcpip_input(struct pbuf *p, struct netif *n);
err_t __wrap_tcpip_input(struct pbuf *p, struct netif *n)
{
    s_got_len = p->tot_len;
    memcpy(s_got, p->payload, p->tot_len < sizeof(s_got) ? p->tot_len : sizeof(s_got));
    return __real_tcpip_input(p, n);
}

/* A frame that wraps around the controller's ring is one frame to the stack, in a buffer of its size. */
static void test_a_frame_in_two_parts_is_one_frame_and_lost_ones_are_counted(void)
{
    uint8_t frame[1514];
    for (size_t i = 0; i < sizeof(frame); i++) frame[i] = (uint8_t)(i * 13);
    netdev_info_t before = info_of(H_eth);
    hal_eth_fake_rx_split(frame, 512, frame + 512, sizeof(frame) - 512);
    CHECK_INT(s_got_len, sizeof(frame));
    CHECK_INT(memcmp(s_got, frame, sizeof(frame)), 0);
    CHECK_INT(s_got_type, PBUF_RAM);
    netdev_info_t after = info_of(H_eth);
    CHECK_INT(after.stats.rx_packets, before.stats.rx_packets + 1);
    CHECK_INT(after.stats.rx_bytes, before.stats.rx_bytes + sizeof(frame));

    hal_eth_fake_rx_split(NULL, 7, NULL, 0);
    after = info_of(H_eth);
    CHECK_INT(after.stats.rx_dropped, before.stats.rx_dropped + 7);
    CHECK_INT(after.stats.rx_packets, before.stats.rx_packets + 1);
}

static void test_ifconfig_down_stops_the_controller_and_up_starts_it(void)
{
    link_up();
    lease(IP4(192, 168, 1, 50), MASK24, IP4(192, 168, 1, 1));
    const int starts = hal_eth_fake.start_calls, removes = lwip_sim.removes;

    struct duneos_ifreq r = named("eth0");
    r.u.flags = 0;
    CHECK_INT(sioc(DUNEOS_SIOCSIFFLAGS, &r), 0);
    CHECK_INT(hal_eth_fake.stop_calls, 1);
    CHECK_INT(lwip_sim.removes, removes + 1);
    CHECK(!(info_of(H_eth).flags & DUNEOS_IFF_UP));
    link_down();

    r = named("eth0");
    r.u.flags = DUNEOS_IFF_UP;
    CHECK_INT(sioc(DUNEOS_SIOCSIFFLAGS, &r), 0);
    CHECK_INT(hal_eth_fake.start_calls, starts + 1);
    CHECK(info_of(H_eth).flags & DUNEOS_IFF_UP);
    link_up();
    CHECK(info_of(H_eth).flags & DUNEOS_IFF_RUNNING);
}

/* What lwIP allocates for the DHCP client is freed with the interface, round after round, with the
 * cable in or out. */
static void test_ten_downs_and_ups_leave_one_dhcp_state(void)
{
    for (int round = 0; round < 10; round++) {
        CHECK_INT(lwip_sim.dhcp_states, 1);
        if (round % 2) link_down();
        struct duneos_ifreq r = named("eth0");
        r.u.flags = 0;
        CHECK_INT(sioc(DUNEOS_SIOCSIFFLAGS, &r), 0);
        CHECK_INT(lwip_sim.dhcp_states, 0);
        r = named("eth0");
        r.u.flags = DUNEOS_IFF_UP;
        CHECK_INT(sioc(DUNEOS_SIOCSIFFLAGS, &r), 0);
        link_up();
        lease(IP4(192, 168, 1, 50), MASK24, IP4(192, 168, 1, 1));
    }
}

/* ---- AC7 --------------------------------------------------------------------------------------- */

static void test_a_static_stanza_applies_once_and_holds(void)
{
    link_down();
    struct duneos_ifreq r = named("eth0");
    set_in(&r, IP4(192, 168, 7, 2));
    CHECK_INT(sioc(DUNEOS_SIOCSIFADDR, &r), 0);
    r = named("eth0");
    set_in(&r, MASK24);
    CHECK_INT(sioc(DUNEOS_SIOCSIFNETMASK, &r), 0);
    CHECK_INT(add_default_route(IP4(192, 168, 7, 1)), 0);
    r = named("eth0");
    r.u.ivalue = 50;
    CHECK_INT(sioc(DUNEOS_SIOCSIFMETRIC, &r), 0);

    const int index = read_int(DUNEOS_SIOCGIFINDEX);
    for (int cycle = 0; cycle < 5; cycle++) {
        link_up();
        CHECK_INT(read_in(DUNEOS_SIOCGIFADDR), IP4(192, 168, 7, 2));
        CHECK_INT(read_in(DUNEOS_SIOCGIFNETMASK), MASK24);
        CHECK_INT(read_int(DUNEOS_SIOCGIFMETRIC), 50);
        CHECK_INT(read_int(DUNEOS_SIOCGIFMETHOD), DUNEOS_IF_METHOD_STATIC);
        uint32_t gw = 0;
        CHECK_INT(netdev_default(&gw), H_eth);
        CHECK_INT(gw, IP4(192, 168, 7, 1));
        CHECK_INT(read_int(DUNEOS_SIOCGIFINDEX), index);
        link_down();
    }
}

static void test_a_dhcp_stanza_applies_once_and_holds(void)
{
    link_down();
    struct duneos_ifreq r = named("eth0");
    r.u.ivalue = DUNEOS_IF_METHOD_DHCP;
    CHECK_INT(sioc(DUNEOS_SIOCSIFMETHOD, &r), 0);
    r = named("eth0");
    r.u.ivalue = 200;
    CHECK_INT(sioc(DUNEOS_SIOCSIFMETRIC, &r), 0);

    link_up();
    lease(IP4(192, 168, 9, 20), MASK24, IP4(192, 168, 9, 1));
    CHECK_INT(add_default_route(IP4(192, 168, 9, 254)), 0);
    CHECK_INT(info_of(H_eth).gw_admin, IP4(192, 168, 9, 254));

    const int index = read_int(DUNEOS_SIOCGIFINDEX);
    for (int cycle = 0; cycle < 5; cycle++) {
        const int starts = lwip_sim.dhcp_starts;
        link_down();
        /* No address now: the administrator's gateway is a pending route, not gone. */
        netdev_info_t gone = info_of(H_eth);
        CHECK_INT(gone.ip, 0);
        CHECK_INT(gone.gw, 0);
        CHECK_INT(gone.gw_admin, IP4(192, 168, 9, 254));

        link_up();
        CHECK_INT(lwip_sim.dhcp_starts, starts + 1);
        lease(IP4(192, 168, 9, 20 + cycle), MASK24, IP4(192, 168, 9, 1));

        CHECK_INT(read_int(DUNEOS_SIOCGIFMETHOD), DUNEOS_IF_METHOD_DHCP);
        CHECK_INT(read_int(DUNEOS_SIOCGIFMETRIC), 200);
        CHECK_INT(read_int(DUNEOS_SIOCGIFINDEX), index);
        netdev_info_t in = info_of(H_eth);
        CHECK_INT(in.gw_admin, IP4(192, 168, 9, 254));
        CHECK_INT(in.gw, IP4(192, 168, 9, 254));
        uint32_t gw = 0;
        CHECK_INT(netdev_default(&gw), H_eth);
        CHECK_INT(gw, IP4(192, 168, 9, 254));
    }
}

static void test_a_lease_on_another_subnet_drops_the_pending_gateway(void)
{
    link_down();
    link_up();
    lease(IP4(172, 16, 0, 9), IP4(255, 255, 0, 0), IP4(172, 16, 0, 1));
    netdev_info_t in = info_of(H_eth);
    CHECK_INT(in.gw_admin, 0);
    CHECK_INT(in.gw, IP4(172, 16, 0, 1));
}

/* ---- AC8 --------------------------------------------------------------------------------------- */

static void test_the_default_route_follows_the_link_and_the_metric(void)
{
    link_down();
    netdev_desc_t w = { .name = "wlan0", .type = NETDEV_WIFI_STA, .mtu = 1500, .metric = 600,
                        .method = NETDEV_ADDR_NONE, .tx = wlan_tx, .mac = { 2, 0, 0, 0, 0, 9 } };
    H_wlan = netdev_register(&w);
    CHECK(H_wlan >= 0);
    CHECK_INT(netdev_set_addr(H_wlan, IP4(10, 0, 0, 5), MASK24), 0);
    CHECK_INT(netdev_set_gateway(H_wlan, IP4(10, 0, 0, 1)), 0);
    CHECK_INT(netdev_set_carrier(H_wlan, true), 0);

    CHECK_INT(netdev_set_addr(H_eth, IP4(192, 168, 7, 2), MASK24), 0);
    CHECK_INT(netdev_set_gateway(H_eth, IP4(192, 168, 7, 1)), 0);
    CHECK_INT(netdev_set_metric(H_eth, 100), 0);
    link_up();
    CHECK_INT(netdev_default(NULL), H_eth);

    link_down();
    CHECK_INT(netdev_default(NULL), H_wlan);

    link_up();
    CHECK_INT(netdev_default(NULL), H_eth);
}

int main(void)
{
    test_eth0_registers_non_transient_with_kernel_defaults();
    test_a_link_event_moves_carrier_and_the_dhcp_client_only();
    test_frames_in_and_out_are_counted();
    test_a_frame_in_two_parts_is_one_frame_and_lost_ones_are_counted();
    test_ifconfig_down_stops_the_controller_and_up_starts_it();
    test_ten_downs_and_ups_leave_one_dhcp_state();
    test_a_static_stanza_applies_once_and_holds();
    test_a_dhcp_stanza_applies_once_and_holds();
    test_a_lease_on_another_subnet_drops_the_pending_gateway();
    test_the_default_route_follows_the_link_and_the_metric();
    return t_report("test_eth_netif");
}
