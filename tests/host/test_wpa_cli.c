/*
 * wpa_cli's command line and the request it sends, from the SHIPPED
 * apps/system/bin/wpa_cli/wpa_cli_cli.c.
 */

#include <string.h>

#include "tassert.h"
#include "wpa_cli_cli.h"

static void test_commands_become_control_requests(void)
{
    wpa_cmd_t c;
    char *scan[] = { "wpa_cli", "scan" };
    wpa_parse(2, scan, &c);
    CHECK_INT(c.kind, WPA_OK);
    CHECK_STR(c.line, "SCAN");

    char *iface[] = { "wpa_cli", "-i", "wlan0", "status" };
    wpa_parse(4, iface, &c);
    CHECK_INT(c.kind, WPA_OK);
    CHECK_STR(c.line, "STATUS");

    char *set[] = { "wpa_cli", "set_network", "0", "ssid", "\"home\"" };
    wpa_parse(5, set, &c);
    CHECK_INT(c.kind, WPA_OK);
    CHECK_STR(c.line, "SET_NETWORK 0 ssid \"home\"");

    char *get[] = { "wpa_cli", "get_network", "0", "psk" };
    wpa_parse(4, get, &c);
    CHECK_INT(c.kind, WPA_OK);
    CHECK_STR(c.line, "GET_NETWORK 0 psk");

    char *sel[] = { "wpa_cli", "select_network", "2" };
    wpa_parse(3, sel, &c);
    CHECK_INT(c.kind, WPA_OK);
    CHECK_STR(c.line, "SELECT_NETWORK 2");
    CHECK(c.timeout_ms >= 35000);

    char *dis[] = { "wpa_cli", "disable_network", "1" };
    wpa_parse(3, dis, &c);
    CHECK_STR(c.line, "DISABLE_NETWORK 1");
}

static void test_bad_command_lines(void)
{
    wpa_cmd_t c;
    char *other[] = { "wpa_cli", "-i", "wlan7", "status" };
    wpa_parse(4, other, &c);
    CHECK_INT(c.kind, WPA_BAD_IFACE);
    CHECK_STR(c.word, "wlan7");

    char *shortset[] = { "wpa_cli", "set_network", "0", "ssid" };
    wpa_parse(4, shortset, &c);
    CHECK_INT(c.kind, WPA_BAD_USAGE);

    char *badid[] = { "wpa_cli", "select_network", "x" };
    wpa_parse(3, badid, &c);
    CHECK_INT(c.kind, WPA_BAD_USAGE);

    char *unk[] = { "wpa_cli", "frob" };
    wpa_parse(2, unk, &c);
    CHECK_INT(c.kind, WPA_BAD_COMMAND);
    CHECK_STR(c.word, "frob");

    char *none[] = { "wpa_cli" };
    wpa_parse(1, none, &c);
    CHECK_INT(c.kind, WPA_BAD_USAGE);

    char *extra[] = { "wpa_cli", "scan", "now" };
    wpa_parse(3, extra, &c);
    CHECK_INT(c.kind, WPA_BAD_USAGE);
}

static void test_a_refusal_is_a_failure(void)
{
    CHECK(wpa_reply_failed("FAIL"));
    CHECK(wpa_reply_failed("FAIL-BUSY"));
    CHECK(!wpa_reply_failed("OK"));
    CHECK(!wpa_reply_failed("0"));
}

int main(void)
{
    test_commands_become_control_requests();
    test_bad_command_lines();
    test_a_refusal_is_a_failure();
    return t_report("test_wpa_cli");
}
