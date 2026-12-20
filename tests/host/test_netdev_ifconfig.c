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

int main(void)
{
    test_wlan_up_with_an_address();
    test_ap_down_has_no_address_line();
    test_loopback_and_no_mac();
    test_default_route_line();
    test_a_small_buffer_is_cut_and_terminated();
    return t_report("test_netdev_ifconfig");
}
