/*
 * The route table file in Linux's net/route layout: the shipped formatter (vfs_procfmt.c)
 * writes it, and ifconfig's shipped parser (ifconfig_fmt.c) reads the default route back out
 * of it. Addresses are lwIP's words, the little-endian hex Linux prints.
 */

#include <string.h>

#include "ifconfig_fmt.h"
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

static void test_the_parser_reads_the_lowest_metric_default(void)
{
    char text[1024];
    table(text, sizeof(text));

    char     dev[16];
    uint32_t gw = 0;
    CHECK_INT(ifc_parse_default_route(text, dev, sizeof(dev), &gw), 0);
    CHECK_STR(dev, "wlan0");
    CHECK_INT(gw, IP4(192, 168, 1, 1));
}

static void test_the_parser_skips_connected_rows_and_reports_none(void)
{
    char text[512];
    char row[128];
    int  n = procfmt_route_header(text, sizeof(text));
    procfmt_route_row("wlan0", IP4(192, 168, 1, 0), 0, PROCFMT_RTF_UP, 0, IP4(255, 255, 255, 0),
                      row, sizeof(row));
    strcpy(text + n, row);

    char     dev[16] = "unset";
    uint32_t gw      = 7;
    CHECK_INT(ifc_parse_default_route(text, dev, sizeof(dev), &gw), -1);
    CHECK_STR(dev, "unset");
    CHECK_INT(gw, 7);

    procfmt_route_header(text, sizeof(text));
    CHECK_INT(ifc_parse_default_route(text, dev, sizeof(dev), &gw), -1);
    CHECK_INT(ifc_parse_default_route("", dev, sizeof(dev), &gw), -1);
}

static void test_the_parser_ignores_a_down_route_and_truncated_rows(void)
{
    char     dev[16];
    uint32_t gw = 0;
    const char *down = "Iface\tDestination\tGateway\tFlags\n"
                       "wlan0\t00000000\t0101A8C0\t0002\t0\t0\t0\t00000000\t0\t0\t0\n"
                       "wlan0\t00000000\t0101A8C0\n";
    CHECK_INT(ifc_parse_default_route(down, dev, sizeof(dev), &gw), -1);
}

int main(void)
{
    test_header();
    test_default_row_for_192_168_1_1_via_wlan0();
    test_connected_row();
    test_a_row_that_does_not_fit_is_an_error();
    test_the_parser_reads_the_lowest_metric_default();
    test_the_parser_skips_connected_rows_and_reports_none();
    test_the_parser_ignores_a_down_route_and_truncated_rows();
    return t_report("test_proc_net_route");
}
