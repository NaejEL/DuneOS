#include "tassert.h"
#include "wpa_cli_cli.h"

#include <errno.h>
#include <stdio.h>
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

static char g_sent[8][64];
static int  g_nsent;
static char g_errs[256];
static known_net_t g_store[KNOWN_YAML_MAX_NETS];
static int g_store_n;
static int g_saves;
static int g_scan_ok;
static int g_send_rc;

static int f_send(const char *cmd, void *ctx)
{
    (void)ctx;
    if (g_send_rc != 0) return g_send_rc;
    snprintf(g_sent[g_nsent++], sizeof g_sent[0], "%s", cmd);
    return 0;
}
static void f_err(const char *t, void *ctx) { (void)ctx; strcat(g_errs, t); strcat(g_errs, "\n"); }
static int f_scan_wait(void *ctx) { (void)ctx; return g_scan_ok ? 0 : -1; }
static void f_scan_results(void *ctx) { say("row", ctx); }
static void f_status(void *ctx) { say("status-block", ctx); }
static int f_load(known_net_t *nets, int *n, void *ctx)
{
    (void)ctx;
    memcpy(nets, g_store, sizeof g_store);
    *n = g_store_n;
    return 0;
}
static int f_save(const known_net_t *nets, int n, void *ctx)
{
    (void)ctx;
    memcpy(g_store, nets, sizeof g_store);
    g_store_n = n;
    g_saves++;
    return 0;
}

static int g_pending;
static int g_pending_fail;
static int f_pending(int delta, void *ctx)
{
    (void)ctx;
    if (g_pending_fail) return -5;
    g_pending += delta;
    if (g_pending < 0) g_pending = 0;
    return g_pending;
}

static int run(int argc, char **argv)
{
    wpa_cmd_t c;
    wpa_parse(argc, argv, &c);
    const wpa_env_t env = { NULL, say, f_err, f_send, f_scan_wait, f_scan_results, f_status,
                            f_load, f_save, f_pending };
    g_out[0] = '\0';
    g_errs[0] = '\0';
    g_nsent = 0;
    return wpa_exec(&c, &env);
}

static void test_exec(void)
{
    memset(g_store, 0, sizeof g_store);
    snprintf(g_store[0].ssid, sizeof g_store[0].ssid, "home");
    snprintf(g_store[0].psk, sizeof g_store[0].psk, "%s", FIXTURE_PSK);
    g_store_n = 1;
    g_scan_ok = 1;
    g_send_rc = 0;

    char *scan[] = { "wpa_cli", "scan" };
    CHECK_INT(run(2, scan), WPA_EXIT_OK);
    CHECK_INT(g_nsent, 1);
    CHECK_STR(g_sent[0], "SCAN");
    CHECK_STR(g_out, "OK\n");
    g_scan_ok = 0;
    CHECK_INT(run(2, scan), WPA_EXIT_FAIL);
    CHECK_STR(g_out, "FAIL\n");
    CHECK(strstr(g_errs, "timed out") != NULL);
    g_scan_ok = 1;

    char *sr[] = { "wpa_cli", "scan_results" };
    CHECK_INT(run(2, sr), WPA_EXIT_OK);
    CHECK_STR(g_out, "bssid / frequency / signal level / flags / ssid\nrow\n");

    char *st[] = { "wpa_cli", "status" };
    CHECK_INT(run(2, st), WPA_EXIT_OK);
    CHECK_STR(g_sent[0], "STATUS");
    CHECK_STR(g_out, "status-block\n");

    char *sel[] = { "wpa_cli", "select_network", "0" };
    CHECK_INT(run(3, sel), WPA_EXIT_OK);
    CHECK_STR(g_sent[0], "JOIN home");
    char *sel9[] = { "wpa_cli", "select_network", "9" };
    CHECK_INT(run(3, sel9), WPA_EXIT_FAIL);
    CHECK_INT(g_nsent, 0);
    CHECK_STR(g_out, "FAIL\n");

    char *dis[] = { "wpa_cli", "disconnect" };
    CHECK_INT(run(2, dis), WPA_EXIT_OK);
    CHECK_STR(g_sent[0], "DISCONNECT");
    char *rec[] = { "wpa_cli", "reconnect" };
    CHECK_INT(run(2, rec), WPA_EXIT_OK);
    CHECK_STR(g_sent[0], "RECONNECT");

    g_send_rc = -1;
    CHECK_INT(run(2, dis), WPA_EXIT_FAIL);
    g_send_rc = 0;

    char *getp[] = { "wpa_cli", "get_network", "0", "psk" };
    CHECK_INT(run(4, getp), WPA_EXIT_FAIL);
    CHECK_STR(g_out, "FAIL\n");
    char *gets[] = { "wpa_cli", "get_network", "0", "ssid" };
    CHECK_INT(run(4, gets), WPA_EXIT_OK);
    CHECK_STR(g_out, "\"home\"\n");

    char *list[] = { "wpa_cli", "list_networks" };
    CHECK_INT(run(2, list), WPA_EXIT_OK);
    CHECK(strstr(g_out, FIXTURE_PSK) == NULL);

    g_pending = 0;
    char *add[] = { "wpa_cli", "add_network" };
    CHECK_INT(run(2, add), WPA_EXIT_OK);
    CHECK_STR(g_out, "1\n");
    CHECK_INT(run(2, add), WPA_EXIT_OK);
    CHECK_STR(g_out, "2\n");
    CHECK_INT(g_pending, 2);
    g_pending_fail = 1;
    CHECK_INT(run(2, add), WPA_EXIT_FAIL);
    CHECK(strstr(g_out, "FAIL") != NULL);
    g_pending_fail = 0;
    char *setn[] = { "wpa_cli", "set_network", "1", "ssid", "\"cafe\"" };
    g_saves = 0;
    CHECK_INT(run(5, setn), WPA_EXIT_OK);
    CHECK_STR(g_out, "OK\n");
    CHECK_INT(g_saves, 1);
    CHECK_STR(g_store[1].ssid, "cafe");
    CHECK_INT(g_pending, 1);
    char *set2[] = { "wpa_cli", "set_network", "2", "ssid", "\"bar\"" };
    CHECK_INT(run(5, set2), WPA_EXIT_OK);
    CHECK_INT(g_pending, 0);
    char *rm[] = { "wpa_cli", "remove_network", "0" };
    CHECK_INT(run(3, rm), WPA_EXIT_OK);
    CHECK_INT(g_store_n, 2);
    CHECK_STR(g_store[0].ssid, "cafe");
    CHECK_STR(g_store[1].ssid, "bar");

    char *bad[] = { "wpa_cli", "frob" };
    CHECK_INT(run(2, bad), WPA_EXIT_USAGE);
    CHECK(strstr(g_errs, "unknown command 'frob'") != NULL);
    char *badi[] = { "wpa_cli", "-i", "wlan7", "status" };
    CHECK_INT(run(4, badi), WPA_EXIT_FAIL);
    CHECK(strstr(g_errs, "No such device") != NULL);
}

int main(void)
{
    test_parse();
    test_edit();
    test_text_never_carries_a_key();
    test_scan_and_status();
    test_exec();
    return t_report("test_wpa_cli");
}
