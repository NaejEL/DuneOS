#include "tassert.h"
#include "iw_cli.h"

#include <string.h>

static iw_kind_t kind(int argc, char **argv)
{
    iw_cmd_t c;
    iw_parse(argc, argv, &c);
    return c.kind;
}

int main(void)
{
    iw_cmd_t c;

    char *dev[] = { "iw", "dev" };
    CHECK_INT(kind(2, dev), IW_DEV);
    char *scan[] = { "iw", "dev", "wlan0", "scan" };
    CHECK_INT(kind(4, scan), IW_SCAN);
    char *passive[] = { "iw", "dev", "wlan0", "scan", "passive" };
    CHECK_INT(kind(5, passive), IW_SCAN_PASSIVE);
    char *scanx[] = { "iw", "dev", "wlan0", "scan", "active" };
    CHECK_INT(kind(5, scanx), IW_BAD_USAGE);
    char *link[] = { "iw", "dev", "wlan0", "link" };
    CHECK_INT(kind(4, link), IW_LINK);
    char *dis[] = { "iw", "dev", "wlan0", "disconnect" };
    CHECK_INT(kind(4, dis), IW_DISCONNECT);
    char *conn[] = { "iw", "dev", "wlan0", "connect", "cafe" };
    iw_parse(5, conn, &c);
    CHECK_INT(c.kind, IW_CONNECT);
    CHECK_STR(c.ssid, "cafe");

    char *noconn[] = { "iw", "dev", "wlan0", "connect" };
    CHECK_INT(kind(4, noconn), IW_BAD_USAGE);
    char *extra[] = { "iw", "dev", "wlan0", "scan", "x" };
    CHECK_INT(kind(5, extra), IW_BAD_USAGE);
    char *other[] = { "iw", "dev", "wlan9", "scan" };
    CHECK_INT(kind(4, other), IW_BAD_IFACE);
    char *none[] = { "iw" };
    CHECK_INT(kind(1, none), IW_BAD_USAGE);
    char *nodev[] = { "iw", "dev", "wlan0" };
    CHECK_INT(kind(3, nodev), IW_BAD_USAGE);

    char *old1[] = { "iw", "scan" };
    iw_parse(2, old1, &c);
    CHECK_INT(c.kind, IW_MOVED);
    CHECK_STR(c.moved, "iw dev wlan0 scan");
    char msg[160];
    CHECK_INT(iw_moved_message(&c, msg, sizeof msg), 1);
    CHECK_STR(msg, "'scan' moved to: iw dev wlan0 scan");
    char *old2[] = { "iw", "join", "--temp", "x" };
    iw_parse(4, old2, &c);
    CHECK_INT(c.kind, IW_MOVED);
    CHECK(strstr(c.moved, "wpa_cli") != NULL);
    char *old3[] = { "iw", "status" };
    iw_parse(2, old3, &c);
    CHECK_INT(c.kind, IW_MOVED);
    CHECK_STR(c.verb, "status");

    CHECK(iw_ssid_ok("a"));
    CHECK(!iw_ssid_ok(""));
    CHECK(!iw_ssid_ok("123456789012345678901234567890123"));

    CHECK_INT(iw_channel_mhz(1), 2412);
    CHECK_INT(iw_channel_mhz(6), 2437);
    CHECK_INT(iw_channel_mhz(14), 2484);
    CHECK_INT(iw_channel_mhz(0), 0);

    char d[3][64];
    CHECK_INT(iw_fmt_dev(d), 3);
    CHECK_STR(d[1], "\tInterface wlan0");
    char b[5][96];
    CHECK_INT(iw_fmt_bss("cafe", -45, 6, 1, b), 5);
    CHECK_STR(b[1], "\tfreq: 2437");
    CHECK_STR(b[2], "\tsignal: -45.00 dBm");
    CHECK_STR(b[3], "\tSSID: cafe");
    char l[4][96];
    CHECK_INT(iw_fmt_link(NULL, 0, 0, l), 1);
    CHECK_STR(l[0], "Not connected.");
    CHECK_INT(iw_fmt_link("cafe", -50, 6, l), 4);
    CHECK_STR(l[0], "Connected to 00:00:00:00:00:00 (on wlan0)");
    CHECK_STR(l[1], "\tSSID: cafe");
    CHECK_STR(l[2], "\tfreq: 2437");
    CHECK_STR(l[3], "\tsignal: -50 dBm");
    CHECK_INT(iw_fmt_link("cafe", -50, 0, l), 3);
    CHECK_STR(l[2], "\tsignal: -50 dBm");

    return t_report("test_iw_cli");
}
