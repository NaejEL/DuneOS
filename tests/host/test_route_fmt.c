/*
 * tests/host/test_route_fmt.c — `route -n`'s table, from the shipped
 * apps/system/bin/route/route_fmt.c over the text the kernel's /proc/net/route prints.
 */

#include <stdio.h>
#include <string.h>

#include "route_fmt.h"
#include "tassert.h"

#define HDR "Iface\tDestination\tGateway \tFlags\tRefCnt\tUse\tMetric\tMask\t\tMTU\tWindow\tIRTT\n"

static void test_header_and_default_row(void)
{
    char out[512];
    const char *file = HDR "wlan0\t00000000\t0101A8C0\t0003\t0\t0\t0\t00000000\t0\t0\t0\n";
    size_t n = route_format_table(file, out, sizeof out);
    CHECK_INT(n, strlen(out));
    CHECK(strstr(out, "Kernel IP routing table\r\n") == out);
    CHECK(strstr(out, "Destination     Gateway         Genmask         Flags Metric Ref    Use Iface\r\n")
          != NULL);
    CHECK(strstr(out, "0.0.0.0         192.168.1.1     0.0.0.0         UG    0      0          0 wlan0\r\n")
          != NULL);
}

static void test_connected_row_and_order(void)
{
    char out[768];
    const char *file = HDR
        "eth0\t00000000\t0100000A\t0003\t0\t0\t100\t00000000\t0\t0\t0\n"
        "eth0\t0000000A\t00000000\t0001\t0\t0\t100\t00FFFFFF\t0\t0\t0\n";
    route_format_table(file, out, sizeof out);
    const char *def = strstr(out, "0.0.0.0         10.0.0.1 ");
    const char *net = strstr(out, "10.0.0.0        0.0.0.0         255.255.255.0   U     100");
    CHECK(def != NULL);
    CHECK(net != NULL);
    CHECK(def < net);
}

static void test_no_routes_and_bad_rows(void)
{
    char out[512];
    route_format_table(HDR, out, sizeof out);
    CHECK_STR(out, "Kernel IP routing table\r\n"
                   "Destination     Gateway         Genmask         Flags Metric Ref    Use Iface\r\n");

    route_format_table("", out, sizeof out);
    CHECK(strstr(out, "Kernel IP routing table") == out);

    route_format_table(HDR "wlan0\t00000000\t0101A8C0\n", out, sizeof out);
    CHECK(strstr(out, "wlan0") == NULL);
}

static void test_small_buffer(void)
{
    char out[40];
    size_t n = route_format_table(HDR, out, sizeof out);
    CHECK(n < sizeof out);
    CHECK_INT(out[n], '\0');
    CHECK_INT(route_format_table(HDR, out, 0), 0);
}

int main(void)
{
    test_header_and_default_row();
    test_connected_row_and_order();
    test_no_routes_and_bad_rows();
    test_small_buffer();
    return t_report("test_route_fmt");
}
