/*
 * ifconfig's pure formatting unit (apps/system/bin/ifconfig/ifconfig_fmt.c), compiled as shipped,
 * against a fixed set of interfaces as getifaddrs would list them: wlan0 up with an address,
 * ap0 down, and the default-route line.
 */
#include <string.h>

#include "ifconfig_fmt.h"
#include "tassert.h"

#define IP4(a, b, c, d) ((uint32_t)(a) | (uint32_t)(b) << 8 | (uint32_t)(c) << 16 | (uint32_t)(d) << 24)

#define IFF_UP        0x0001
#define IFF_BROADCAST 0x0002
#define IFF_LOOPBACK  0x0008
#define IFF_RUNNING   0x0040
#define IFF_MULTICAST 0x1000

static void test_wlan_up_with_an_address(void)
{
    ifc_view_t v = {
        .name = "wlan0", .flags = IFF_UP | IFF_BROADCAST | IFF_RUNNING | IFF_MULTICAST,
        .has_addr = true, .ip = IP4(192, 168, 1, 50), .mask = IP4(255, 255, 255, 0),
        .has_mac = true, .mac = { 0x02, 0x11, 0x22, 0x33, 0x44, 0x55 },
        .rx_packets = 10, .rx_bytes = 1500, .rx_errors = 1, .rx_dropped = 2,
        .tx_packets = 7, .tx_bytes = 900, .tx_errors = 0, .tx_dropped = 3,
    };
    char out[512];
    size_t n = ifc_format_iface(out, sizeof(out), &v);
    CHECK_INT(n, strlen(out));
    CHECK_STR(out,
              "wlan0: flags=4163<UP,BROADCAST,RUNNING,MULTICAST>\r\n"
              "       inet 192.168.1.50  netmask 255.255.255.0\r\n"
              "       ether 02:11:22:33:44:55\r\n"
              "       RX packets 10  bytes 1500  errors 1  dropped 2\r\n"
              "       TX packets 7  bytes 900  errors 0  dropped 3\r\n");
}

static void test_ap_down_has_no_address_line(void)
{
    ifc_view_t v = {
        .name = "ap0", .flags = IFF_BROADCAST | IFF_MULTICAST,
        .has_mac = true, .mac = { 0x02, 0x11, 0x22, 0x33, 0x44, 0x56 },
    };
    char out[512];
    ifc_format_iface(out, sizeof(out), &v);
    CHECK_STR(out,
              "ap0: flags=4098<BROADCAST,MULTICAST>\r\n"
              "       ether 02:11:22:33:44:56\r\n"
              "       RX packets 0  bytes 0  errors 0  dropped 0\r\n"
              "       TX packets 0  bytes 0  errors 0  dropped 0\r\n");
    CHECK(strstr(out, "inet") == NULL);
}

static void test_loopback_and_no_mac(void)
{
    ifc_view_t v = {
        .name = "lo", .flags = IFF_UP | IFF_LOOPBACK | IFF_RUNNING,
        .has_addr = true, .ip = IP4(127, 0, 0, 1), .mask = IP4(255, 0, 0, 0),
    };
    char out[512];
    ifc_format_iface(out, sizeof(out), &v);
    CHECK(strstr(out, "lo: flags=73<UP,LOOPBACK,RUNNING>\r\n") == out);
    CHECK(strstr(out, "inet 127.0.0.1  netmask 255.0.0.0") != NULL);
    CHECK(strstr(out, "ether") == NULL);
}

static void test_default_route_line(void)
{
    char out[96];
    ifc_format_default(out, sizeof(out), "wlan0", IP4(192, 168, 1, 1));
    CHECK_STR(out, "default via 192.168.1.1 dev wlan0\r\n");
    ifc_format_default(out, sizeof(out), NULL, 0);
    CHECK_STR(out, "no default route\r\n");
}

static void test_a_small_buffer_is_cut_and_terminated(void)
{
    ifc_view_t v = { .name = "wlan0", .flags = IFF_UP, .has_addr = true,
                     .ip = IP4(10, 0, 0, 2), .mask = IP4(255, 255, 255, 0) };
    char out[24];
    memset(out, 'x', sizeof(out));
    size_t n = ifc_format_iface(out, sizeof(out), &v);
    CHECK(n < sizeof(out));
    CHECK_INT(out[n], '\0');
    CHECK_INT(ifc_format_iface(out, 0, &v), 0);
}

/* ---- the whole run, over a fake platform ------------------------------------------------------- */

typedef struct {
    int          sock;            /* what socket() answers: a fd, or -1 */
    int          errno_;          /* why it failed */
    int          n_ifaces;
    const char  *names[4];
    int          route_found;
    int          sock_opens, sock_closes, iface_calls_with_sock;
    char         out[1024];
    size_t       used;
    int          set_rc, set_calls, set_up_seen;
    char         set_name[16];
    bool         eth_carrier;     /* eth0 in the registry: its carrier */
    bool         has_dev_eth;     /* /dev/eth0 exists */
    int          legacy_calls;    /* the /dev/eth0 report, opened */
    ifc_legacy_eth_t legacy;      /* what /dev/eth0 and the old getter would answer */
} fake_t;

static int f_open(void *c)
{
    fake_t *f = c;
    f->sock_opens++;
    return f->sock;
}

static void f_close(void *c, int fd)
{
    fake_t *f = c;
    (void)fd;
    f->sock_closes++;
}

static int f_iface(void *c, int idx, int sock, ifc_view_t *v)
{
    fake_t *f = c;
    if (idx >= f->n_ifaces) return 0;
    if (sock >= 0) f->iface_calls_with_sock++;
    memset(v, 0, sizeof(*v));
    v->name = f->names[idx];
    v->flags = IFF_UP | IFF_RUNNING;
    if (strcmp(v->name, "eth0") == 0) {
        v->flags = IFF_UP | IFF_BROADCAST | IFF_MULTICAST | (f->eth_carrier ? IFF_RUNNING : 0);
        v->has_mac = true;
        memcpy(v->mac, "\x02\x11\x22\x33\x44\x55", 6);
    }
    if (strcmp(v->name, "wlan0") == 0) {
        v->has_addr = true;
        v->ip = IP4(192, 168, 1, 50);
        v->mask = IP4(255, 255, 255, 0);
    }
    return 1;
}

static int f_route(void *c, int sock, char *dev, size_t devsz, uint32_t *gw)
{
    fake_t *f = c;
    (void)sock;
    if (!f->route_found) return -1;
    strncpy(dev, "wlan0", devsz);
    *gw = IP4(192, 168, 1, 1);
    return 0;
}

static void f_out(void *c, const char *t)
{
    fake_t *f = c;
    size_t n = strlen(t);
    if (f->used + n < sizeof(f->out)) {
        memcpy(f->out + f->used, t, n + 1);
        f->used += n;
    }
}

static int f_set_up(void *c, int sock, const char *name, bool up)
{
    fake_t *f = c;
    (void)sock;
    f->set_calls++;
    f->set_up_seen = up;
    strncpy(f->set_name, name, sizeof(f->set_name) - 1);
    return f->set_rc;
}

/* The environment's report for a wired link that is not in the registry: it opens /dev/eth0. */
static void f_no_eth(void *c)
{
    fake_t *f = c;
    char text[320];
    if (!f->has_dev_eth) return;
    f->legacy_calls++;
    ifc_format_legacy_eth(text, sizeof(text), &f->legacy);
    f_out(c, text);
}

static int run(fake_t *f, const char *only)
{
    ifc_env_t env = { .ctx = f, .sock_open = f_open, .sock_close = f_close, .iface = f_iface,
                      .default_route = f_route, .out = f_out, .set_up = f_set_up,
                      .no_eth = f_no_eth };
    f->out[0] = '\0';
    f->used = 0;
    return ifc_run(&env, only);
}

static void test_run_without_a_network_layer_lists_nothing(void)
{
    fake_t f = { .sock = -1, .errno_ = 97 /* EAFNOSUPPORT */ };
    CHECK_INT(run(&f, NULL), 0);
    CHECK_STR(f.out, "no default route\r\n");
    CHECK_INT(f.sock_closes, 0);
}

static void test_run_with_the_stack_down_lists_nothing(void)
{
    fake_t f = { .sock = -1, .errno_ = 100 /* ENETDOWN */ };
    CHECK_INT(run(&f, NULL), 0);
    CHECK_STR(f.out, "no default route\r\n");
}

static void test_run_lists_lo_and_wlan0_then_the_default_route(void)
{
    fake_t f = { .sock = 5, .n_ifaces = 2, .names = { "lo", "wlan0" }, .route_found = 1 };
    CHECK_INT(run(&f, NULL), 0);
    CHECK_STR(f.out,
              "lo: flags=65<UP,RUNNING>\r\n"
              "       RX packets 0  bytes 0  errors 0  dropped 0\r\n"
              "       TX packets 0  bytes 0  errors 0  dropped 0\r\n"
              "wlan0: flags=65<UP,RUNNING>\r\n"
              "       inet 192.168.1.50  netmask 255.255.255.0\r\n"
              "       RX packets 0  bytes 0  errors 0  dropped 0\r\n"
              "       TX packets 0  bytes 0  errors 0  dropped 0\r\n"
              "default via 192.168.1.1 dev wlan0\r\n");
    CHECK_INT(f.sock_closes, 1);
    CHECK_INT(f.iface_calls_with_sock, 2);

    f.route_found = 0;
    CHECK_INT(run(&f, NULL), 0);
    CHECK(strstr(f.out, "no default route\r\n") != NULL);
}

static void test_run_for_one_name(void)
{
    fake_t f = { .sock = 5, .n_ifaces = 2, .names = { "lo", "wlan0" }, .route_found = 1 };
    CHECK_INT(run(&f, "nope0"), 0);
    CHECK_STR(f.out, "ifconfig: nope0: no such interface\r\n");
    CHECK_INT(run(&f, "lo"), 0);
    CHECK(strstr(f.out, "default via") == NULL);
    CHECK(strstr(f.out, "wlan0") == NULL);
}


/* NET-CORE-02a: a registered eth0 is listed from the registry's faces, and /dev/eth0 stays closed. */
static void test_a_registered_eth0_never_opens_the_deprecated_node(void)
{
    fake_t f = { .sock = 5, .n_ifaces = 2, .names = { "lo", "eth0" }, .route_found = 0, .has_dev_eth = true };

    f.eth_carrier = true;
    CHECK_INT(run(&f, NULL), 0);
    CHECK(strstr(f.out, "eth0: flags=4163<UP,BROADCAST,RUNNING,MULTICAST>\r\n") != NULL);
    CHECK(strstr(f.out, "       ether 02:11:22:33:44:55\r\n") != NULL);
    CHECK_INT(f.legacy_calls, 0);

    f.eth_carrier = false;
    CHECK_INT(run(&f, NULL), 0);
    CHECK(strstr(f.out, "eth0: flags=4099<UP,BROADCAST,MULTICAST>\r\n") != NULL);
    CHECK(strstr(f.out, "       ether 02:11:22:33:44:55\r\n") != NULL);
    CHECK_INT(f.legacy_calls, 0);

    CHECK_INT(run(&f, "eth0"), 0);
    CHECK(strstr(f.out, "link:") == NULL);
    CHECK_INT(f.legacy_calls, 0);
}

/* With no eth0 in the registry the report is what the release before the registry printed. */
static void test_without_a_registry_eth0_the_old_report_is_unchanged(void)
{
    fake_t f = { .sock = 5, .n_ifaces = 2, .names = { "lo", "wlan0" }, .route_found = 1, .has_dev_eth = true };

    f.legacy = (ifc_legacy_eth_t){ .up = true, .speed_mbps = 100, .full_duplex = true, .has_info = true,
                                   .ip = "192.168.1.9", .netmask = "255.255.255.0", .gw = "192.168.1.1",
                                   .mac = "02:11:22:33:44:55" };
    CHECK_INT(run(&f, NULL), 0);
    CHECK_INT(f.legacy_calls, 1);
    CHECK(strstr(f.out,
                 "eth0:  inet 192.168.1.9  netmask 255.255.255.0  gateway 192.168.1.1\r\n"
                 "       ether 02:11:22:33:44:55\r\n"
                 "       link: up, 100 Mbps full-duplex\r\n"
                 "default via 192.168.1.1 dev wlan0\r\n") != NULL);

    char text[320];
    f.legacy = (ifc_legacy_eth_t){ .up = true, .speed_mbps = 10, .full_duplex = false };
    ifc_format_legacy_eth(text, sizeof(text), &f.legacy);
    CHECK_STR(text,
              "eth0:  link up, no IP yet (DHCP pending)\r\n"
              "       link: up, 10 Mbps half-duplex\r\n");

    f.legacy = (ifc_legacy_eth_t){ 0 };
    ifc_format_legacy_eth(text, sizeof(text), &f.legacy);
    CHECK_STR(text, "eth0:  no link\r\n");
    CHECK_INT(ifc_format_legacy_eth(text, 0, &f.legacy), 0);
}


static int parse(const char *a1, const char *a2, ifc_cmd_t *c)
{
    char *argv[4] = { "ifconfig", (char *)a1, (char *)a2, NULL };
    int argc = a1 ? (a2 ? 3 : 2) : 1;
    return ifc_parse(argc, argv, c);
}

static void test_the_argument_unit_accepts_up_and_down(void)
{
    ifc_cmd_t c;
    CHECK_INT(parse(NULL, NULL, &c), 0);
    CHECK_INT(c.act, IFC_LIST);
    CHECK(c.name == NULL);
    CHECK_INT(parse("wlan0", NULL, &c), 0);
    CHECK_INT(c.act, IFC_LIST);
    CHECK_STR(c.name, "wlan0");
    CHECK_INT(parse("wlan0", "down", &c), 0);
    CHECK_INT(c.act, IFC_SET_DOWN);
    CHECK_STR(c.name, "wlan0");
    CHECK_INT(parse("ap0", "up", &c), 0);
    CHECK_INT(c.act, IFC_SET_UP);
    CHECK_INT(parse("wlan0", "sideways", &c), 2);
    char *many[5] = { "ifconfig", "wlan0", "down", "now", NULL };
    CHECK_INT(ifc_parse(4, many, &c), 2);
}

static void test_down_and_up_reach_the_kernel_and_an_unknown_interface_fails(void)
{
    fake_t f = { .sock = 5, .n_ifaces = 2, .names = { "lo", "wlan0" } };
    ifc_env_t env = { .ctx = &f, .sock_open = f_open, .sock_close = f_close, .iface = f_iface,
                      .default_route = f_route, .out = f_out, .set_up = f_set_up };

    CHECK_INT(ifc_run_set(&env, "wlan0", false), 0);
    CHECK_INT(f.set_calls, 1);
    CHECK_STR(f.set_name, "wlan0");
    CHECK_INT(f.set_up_seen, 0);
    CHECK_INT(ifc_run_set(&env, "wlan0", true), 0);
    CHECK_INT(f.set_up_seen, 1);
    CHECK_INT(f.sock_closes, 2);

    f.out[0] = '\0';
    f.used = 0;
    CHECK_INT(ifc_run_set(&env, "nope0", false), 1);
    CHECK_STR(f.out, "ifconfig: nope0: no such interface\r\n");
    CHECK_INT(f.set_calls, 2);

    f.out[0] = '\0';
    f.used = 0;
    f.set_rc = -1;
    CHECK_INT(ifc_run_set(&env, "lo", false), 1);
    CHECK_STR(f.out, "ifconfig: lo: operation not permitted\r\n");
}

int main(void)
{
    test_run_without_a_network_layer_lists_nothing();
    test_run_with_the_stack_down_lists_nothing();
    test_run_lists_lo_and_wlan0_then_the_default_route();
    test_run_for_one_name();
    test_a_registered_eth0_never_opens_the_deprecated_node();
    test_without_a_registry_eth0_the_old_report_is_unchanged();
    test_wlan_up_with_an_address();
    test_ap_down_has_no_address_line();
    test_loopback_and_no_mac();
    test_default_route_line();
    test_a_small_buffer_is_cut_and_terminated();
    test_the_argument_unit_accepts_up_and_down();
    test_down_and_up_reach_the_kernel_and_an_unknown_interface_fails();
    return t_report("test_netdev_ifconfig");
}
