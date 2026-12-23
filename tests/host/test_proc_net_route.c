/*
 * The route table file in Linux's net/route layout: the shipped formatter (vfs_procfmt.c)
 * writes it, and route's shipped formatter (route_fmt.c) reads it back as the `route -n` table. Addresses are lwIP's words, the little-endian hex Linux prints.
 */

#include <string.h>

#include "route_fmt.h"
#include "tassert.h"
#include "vfs_procfmt.h"

#define IP4(a, b, c, d) ((uint32_t)(a) | (uint32_t)(b) << 8 | (uint32_t)(c) << 16 | (uint32_t)(d) << 24)

static void test_header(void)
{
    char buf[128];
    int  n = procfmt_route_header(buf, sizeof(buf));
    CHECK(n > 0);
    CHECK_STR(buf, "Iface\tDestination\tGateway \tFlags\tRefCnt\tUse\tMetric\tMask\t\tMTU\tWindow\tIRTT\n");
}

static void test_default_row_for_192_168_1_1_via_wlan0(void)
{
    char buf[128];
    int  n = procfmt_route_row("wlan0", 0, IP4(192, 168, 1, 1), PROCFMT_RTF_UP | PROCFMT_RTF_GATEWAY,
                               0, 0, buf, sizeof(buf));
    CHECK_STR(buf, "wlan0\t00000000\t0101A8C0\t0003\t0\t0\t0\t00000000\t0\t0\t0\n");
    CHECK_INT(n, (int)strlen(buf));
}

static void test_connected_row(void)
{
    char buf[128];
    procfmt_route_row("wlan0", IP4(192, 168, 1, 0), 0, PROCFMT_RTF_UP, 100, IP4(255, 255, 255, 0),
                      buf, sizeof(buf));
    CHECK_STR(buf, "wlan0\t0001A8C0\t00000000\t0001\t0\t0\t100\t00FFFFFF\t0\t0\t0\n");
}

static void test_a_row_that_does_not_fit_is_an_error(void)
{
    char buf[8];
    CHECK(procfmt_route_row("wlan0", 0, 0, 1, 0, 0, buf, sizeof(buf)) < 0);
}

static void table(char *out, size_t cap)
{
    char row[128];
    int  n = procfmt_route_header(out, cap);
    procfmt_route_row("eth0", 0, IP4(10, 0, 0, 1), PROCFMT_RTF_UP | PROCFMT_RTF_GATEWAY, 100, 0,
                      row, sizeof(row));
    strcpy(out + n, row);
    n += (int)strlen(row);
    procfmt_route_row("eth0", IP4(10, 0, 0, 0), 0, PROCFMT_RTF_UP, 100, IP4(255, 255, 255, 0),
                      row, sizeof(row));
    strcpy(out + n, row);
    n += (int)strlen(row);
    procfmt_route_row("wlan0", 0, IP4(192, 168, 1, 1), PROCFMT_RTF_UP | PROCFMT_RTF_GATEWAY, 50, 0,
                      row, sizeof(row));
    strcpy(out + n, row);
}

static void test_the_table_lists_every_row_the_kernel_wrote(void)
{
    char text[1024], out[1024];
    table(text, sizeof(text));
    route_format_table(text, out, sizeof(out));

    CHECK(strstr(out, "0.0.0.0         10.0.0.1        0.0.0.0         UG    100    0          0 eth0\r\n")
          != NULL);
    CHECK(strstr(out, "10.0.0.0        0.0.0.0         255.255.255.0   U     100    0          0 eth0\r\n")
          != NULL);
    CHECK(strstr(out, "0.0.0.0         192.168.1.1     0.0.0.0         UG    50     0          0 wlan0\r\n")
          != NULL);
}

static void test_a_truncated_row_is_left_out(void)
{
    char out[512];
    const char *down = "Iface\tDestination\tGateway\tFlags\n"
                       "wlan0\t00000000\t0101A8C0\n";
    route_format_table(down, out, sizeof(out));
    CHECK(strstr(out, "wlan0") == NULL);
}

int main(void)
{
    test_header();
    test_default_row_for_192_168_1_1_via_wlan0();
    test_connected_row();
    test_a_row_that_does_not_fit_is_an_error();
    test_the_table_lists_every_row_the_kernel_wrote();
    test_a_truncated_row_is_left_out();
    return t_report("test_proc_net_route");
}
