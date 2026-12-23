#include "tassert.h"
#include "wpa_cli_cli.h"

#include <errno.h>
#include <string.h>

#define FIXTURE_PSK "s3cr3t-fixture"

static char g_out[4096];

static void say(const char *line, void *ctx)
{
    (void)ctx;
    strcat(g_out, line);
    strcat(g_out, "\n");
}

static wpa_kind_t kind(int argc, char **argv)
{
    wpa_cmd_t c;
    wpa_parse(argc, argv, &c);
    return c.kind;
}

static void test_parse(void)
{
    wpa_cmd_t c;
    char *scan[] = { "wpa_cli", "scan" };
    CHECK_INT(kind(2, scan), WPA_SCAN);
    char *iface[] = { "wpa_cli", "-i", "wlan0", "status" };
    CHECK_INT(kind(4, iface), WPA_STATUS);
    char *other[] = { "wpa_cli", "-i", "wlan7", "status" };
    wpa_parse(4, other, &c);
    CHECK_INT(c.kind, WPA_BAD_IFACE);
    CHECK_STR(c.word, "wlan7");
    char *set[] = { "wpa_cli", "set_network", "0", "ssid", "\"home\"" };
    wpa_parse(5, set, &c);
    CHECK_INT(c.kind, WPA_SET_NETWORK);
    CHECK_INT(c.id, 0);
    CHECK_STR(c.var, "ssid");
    CHECK_STR(c.value, "\"home\"");
    char *shortset[] = { "wpa_cli", "set_network", "0", "ssid" };
    CHECK_INT(kind(4, shortset), WPA_BAD_USAGE);
    char *badid[] = { "wpa_cli", "select_network", "x" };
    CHECK_INT(kind(3, badid), WPA_BAD_USAGE);
    char *unk[] = { "wpa_cli", "frob" };
    wpa_parse(2, unk, &c);
    CHECK_INT(c.kind, WPA_BAD_COMMAND);
    CHECK_STR(c.word, "frob");
    char *none[] = { "wpa_cli" };
    CHECK_INT(kind(1, none), WPA_BAD_USAGE);
    char *extra[] = { "wpa_cli", "scan", "now" };
    CHECK_INT(kind(3, extra), WPA_BAD_USAGE);
}

static void test_edit(void)
{
    known_net_t nets[KNOWN_YAML_MAX_NETS];
    int n = 0;
    char v[96];

    CHECK_INT(wpa_net_add(nets, &n, KNOWN_YAML_MAX_NETS), 0);
    CHECK_INT(wpa_net_set(nets, &n, 0, "psk", "\"" FIXTURE_PSK "\""), -ENOENT);
    CHECK_INT(wpa_net_set(nets, &n, 0, "ssid", "\"home\""), 0);
    CHECK_INT(n, 1);
    CHECK_STR(nets[0].ssid, "home");
    CHECK_STR(nets[0].psk, "");
    CHECK_INT(wpa_net_set(nets, &n, 0, "psk", "\"" FIXTURE_PSK "\""), 0);
    CHECK_STR(nets[0].psk, FIXTURE_PSK);
    CHECK_INT(wpa_net_set(nets, &n, 0, "psk", "\"short\""), -EINVAL);
    CHECK_INT(wpa_net_set(nets, &n, 0, "psk", "unquotedpass"), -EINVAL);
    CHECK_INT(wpa_net_set(nets, &n, 2, "ssid", "\"x\""), -ENOENT);
    CHECK_INT(wpa_net_set(nets, &n, 1, "ssid", "peer"), 0);
    CHECK_INT(n, 2);
    CHECK_STR(nets[1].ssid, "peer");
    CHECK_INT(wpa_net_set(nets, &n, 1, "key_mgmt", "NONE"), 0);
    CHECK_INT(wpa_net_set(nets, &n, 1, "key_mgmt", "SAE"), -EINVAL);
    CHECK_INT(wpa_net_set(nets, &n, 1, "bogus", "1"), -EINVAL);
    CHECK_INT(wpa_net_set(nets, &n, 1, "ssid", "\"123456789012345678901234567890123\""), -EINVAL);

    CHECK_INT(wpa_net_get(nets, n, 0, "psk", v, sizeof v), -EPERM);
    CHECK_INT(wpa_net_get(nets, n, 0, "ssid", v, sizeof v), 0);
    CHECK_STR(v, "\"home\"");
    CHECK_INT(wpa_net_get(nets, n, 0, "key_mgmt", v, sizeof v), 0);
    CHECK_STR(v, "WPA-PSK");
    CHECK_INT(wpa_net_get(nets, n, 1, "key_mgmt", v, sizeof v), 0);
    CHECK_STR(v, "NONE");
    CHECK_INT(wpa_net_get(nets, n, 5, "ssid", v, sizeof v), -ENOENT);

    CHECK_INT(wpa_net_remove(nets, &n, 0), 0);
    CHECK_INT(n, 1);
    CHECK_STR(nets[0].ssid, "peer");
    CHECK_INT(wpa_net_remove(nets, &n, 4), -ENOENT);

    int full = KNOWN_YAML_MAX_NETS;
    CHECK_INT(wpa_net_add(nets, &full, KNOWN_YAML_MAX_NETS), -ENOSPC);
}

static void test_text_never_carries_a_key(void)
{
    known_net_t nets[2] = { { .ssid = "home", .psk = FIXTURE_PSK }, { .ssid = "peer", .psk = "" } };
    g_out[0] = '\0';
    wpa_fmt_list(nets, 2, say, NULL);
    CHECK_STR(g_out, "network id / ssid / bssid / flags\n0\thome\tany\t\n1\tpeer\tany\t\n");

    char v[96];
    wpa_net_get(nets, 2, 0, "psk", v, sizeof v);
    strcat(g_out, v);

    wpa_fmt_status(2, "home", "10.0.0.5", say, NULL);
    CHECK(strstr(g_out, "wpa_state=COMPLETED\nssid=home\nip_address=10.0.0.5\n") != NULL);
    CHECK(strstr(g_out, FIXTURE_PSK) == NULL);
}

static void test_scan_and_status(void)
{
    char row[128];
    wpa_fmt_scan_row("cafe", -45, 6, 1, row, sizeof row);
    CHECK_STR(row, "00:00:00:00:00:00\t2437\t-45\t[WPA2-PSK-CCMP][ESS]\tcafe");
    wpa_fmt_scan_row("open", -80, 1, 0, row, sizeof row);
    CHECK_STR(row, "00:00:00:00:00:00\t2412\t-80\t[ESS]\topen");

    g_out[0] = '\0';
    wpa_fmt_scan_header(say, NULL);
    CHECK_STR(g_out, "bssid / frequency / signal level / flags / ssid\n");

    g_out[0] = '\0';
    wpa_fmt_status(0, "", NULL, say, NULL);
    CHECK_STR(g_out, "wpa_state=DISCONNECTED\n");
    g_out[0] = '\0';
    wpa_fmt_status(1, "home", NULL, say, NULL);
    CHECK_STR(g_out, "wpa_state=ASSOCIATING\nssid=home\n");
}

int main(void)
{
    test_parse();
    test_edit();
    test_text_never_carries_a_key();
    test_scan_and_status();
    return t_report("test_wpa_cli");
}
