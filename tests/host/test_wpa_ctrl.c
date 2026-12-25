/*
 * wpa_supplicant's control verbs and the shape of their replies, from the SHIPPED
 * apps/system/wpa_supplicant/wpa_ctrl.c run over a fake radio.
 */

#include <errno.h>
#include <stdio.h>
#include <string.h>

#include "duneos/wifi.h"
#include "duneos/wpa_client.h"
#include "wpa_ctrl.h"
#include "tassert.h"

typedef struct {
    int scans, selects, saves, disconnects, reconnects;
    int last_id, last_temp;
    int connected_id;
    int survey_passive;
} fake_t;

static int f_scan(void *c) { ((fake_t *)c)->scans++; return 0; }

static int f_survey(void *c, int passive, duneos_wifi_bss_t *rows, int max)
{
    ((fake_t *)c)->survey_passive = passive;
    if (max < 1) return 0;
    memset(&rows[0], 0, sizeof rows[0]);
    rows[0].bssid[0] = 0xaa;
    rows[0].bssid[5] = 0x01;
    rows[0].channel = 6;
    rows[0].rssi = -50;
    rows[0].auth = DUNEOS_WIFI_AUTH_WPA2_PSK;
    snprintf(rows[0].ssid, sizeof rows[0].ssid, "HomeNet");
    return 1;
}

static int f_survey_full(void *c, int passive, duneos_wifi_bss_t *rows, int max)
{
    (void)c; (void)passive;
    int n = max < DUNEOS_WIFI_SURVEY_MAX ? max : DUNEOS_WIFI_SURVEY_MAX;
    for (int i = 0; i < n; i++) {
        memset(&rows[i], 0, sizeof rows[i]);
        rows[i].bssid[5] = (uint8_t)i;
        rows[i].channel = 11;
        rows[i].rssi = -90;
        rows[i].auth = DUNEOS_WIFI_AUTH_WPA2_PSK;
        snprintf(rows[i].ssid, sizeof rows[i].ssid, "%032d", i);
    }
    return n;
}

static void f_status(void *c, wpa_status_t *st)
{
    fake_t *f = c;
    if (f->connected_id >= 0) {
        st->state = WPA_STATE_UP;
        st->id = f->connected_id;
        snprintf(st->ssid, sizeof st->ssid, "HomeNet");
        snprintf(st->ip, sizeof st->ip, "192.168.1.9");
    } else {
        st->state = WPA_STATE_DOWN;
    }
}

static int f_select(void *c, int id, int temp)
{
    fake_t *f = c;
    f->selects++;
    f->last_id = id;
    f->last_temp = temp;
    return 0;
}

static int f_select_fail(void *c, int id, int temp)
{
    (void)c; (void)id; (void)temp;
    return -EIO;
}

static void f_disc(void *c) { ((fake_t *)c)->disconnects++; }
static void f_reco(void *c) { ((fake_t *)c)->reconnects++; }
static int f_save(void *c, const wpa_conf_t *conf) { (void)conf; ((fake_t *)c)->saves++; return 0; }

static wpa_ctrl_ops_t ops_for(fake_t *f)
{
    wpa_ctrl_ops_t o = { f, f_scan, f_survey, f_status, f_select, f_disc, f_reco, f_save };
    return o;
}

static const char *run(wpa_conf_t *c, const wpa_ctrl_ops_t *o, const char *line)
{
    static char reply[1024];
    wpa_ctrl_exec(c, o, line, reply, sizeof reply);
    return reply;
}

static void test_reply_shapes(void)
{
    wpa_conf_t c;
    fake_t f = { .connected_id = -1 };
    wpa_ctrl_ops_t o = ops_for(&f);
    wpa_conf_init(&c);
    c.update_config = 1;

    CHECK_STR(run(&c, &o, "PING"), "PONG");
    CHECK_STR(run(&c, &o, "NOPE"), "UNKNOWN COMMAND");
    CHECK_STR(run(&c, &o, "SCAN"), "OK");
    CHECK_INT(f.scans, 1);
    CHECK_STR(run(&c, &o, "ADD_NETWORK"), "0");
    CHECK_STR(run(&c, &o, "ADD_NETWORK"), "1");
    CHECK_STR(run(&c, &o, "SET_NETWORK 0 ssid \"HomeNet\""), "OK");
    CHECK_STR(run(&c, &o, "SET_NETWORK 0 psk \"fake-secret-AC7\""), "OK");
    CHECK_STR(run(&c, &o, "SET_NETWORK 0 eap PEAP"), "FAIL");
    CHECK_STR(run(&c, &o, "SET_NETWORK 9 ssid \"x\""), "FAIL");
    CHECK_STR(run(&c, &o, "GET_NETWORK 0 ssid"), "\"HomeNet\"");
    CHECK_STR(run(&c, &o, "DISABLE_NETWORK 0"), "OK");
    CHECK_STR(run(&c, &o, "ENABLE_NETWORK 0"), "OK");
    CHECK_STR(run(&c, &o, "DISCONNECT"), "OK");
    CHECK_STR(run(&c, &o, "RECONNECT"), "OK");
    CHECK_INT(f.disconnects, 1);
    CHECK_INT(f.reconnects, 1);
    CHECK_STR(run(&c, &o, "REMOVE_NETWORK 1"), "OK");
    CHECK_STR(run(&c, &o, "REMOVE_NETWORK 1"), "FAIL");
}

static void test_get_network_psk_answers_fail_and_never_echoes_it(void)
{
    wpa_conf_t c;
    fake_t f = { .connected_id = -1 };
    wpa_ctrl_ops_t o = ops_for(&f);
    wpa_conf_init(&c);
    run(&c, &o, "ADD_NETWORK");
    run(&c, &o, "SET_NETWORK 0 ssid \"HomeNet\"");
    run(&c, &o, "SET_NETWORK 0 psk \"fake-secret-AC7\"");
    const char *r = run(&c, &o, "GET_NETWORK 0 psk");
    CHECK_STR(r, "FAIL");
    CHECK(strstr(run(&c, &o, "LIST_NETWORKS"), "fake-secret-AC7") == NULL);
    CHECK(strstr(run(&c, &o, "STATUS"), "fake-secret-AC7") == NULL);
}

static void test_list_networks_and_status_name_the_current_one(void)
{
    wpa_conf_t c;
    fake_t f = { .connected_id = 0 };
    wpa_ctrl_ops_t o = ops_for(&f);
    wpa_conf_init(&c);
    run(&c, &o, "ADD_NETWORK");
    run(&c, &o, "SET_NETWORK 0 ssid \"HomeNet\"");
    run(&c, &o, "SET_NETWORK 0 psk \"12345678\"");
    const char *l = run(&c, &o, "LIST_NETWORKS");
    CHECK(strstr(l, "network id / ssid / bssid / flags") != NULL);
    CHECK(strstr(l, "0\tHomeNet\tany\t[CURRENT]") != NULL);
    const char *s = run(&c, &o, "STATUS");
    CHECK(strstr(s, "wpa_state=COMPLETED") != NULL);
    CHECK(strstr(s, "ssid=HomeNet") != NULL);
    CHECK(strstr(s, "ip_address=192.168.1.9") != NULL);
}

static void test_scan_results_and_the_passive_survey(void)
{
    wpa_conf_t c;
    fake_t f = { .connected_id = -1 };
    wpa_ctrl_ops_t o = ops_for(&f);
    wpa_conf_init(&c);
    const char *r = run(&c, &o, "SCAN_RESULTS");
    CHECK(strstr(r, "aa:00:00:00:00:01\t2437\t-50\t") != NULL);
    CHECK(strstr(r, "HomeNet") != NULL);
    CHECK_INT(f.survey_passive, 0);
    run(&c, &o, "DUNEOS_SURVEY_PASSIVE");
    CHECK_INT(f.survey_passive, 1);
}

static void test_a_session_join_is_never_saved(void)
{
    wpa_conf_t c;
    fake_t f = { .connected_id = -1 };
    wpa_ctrl_ops_t o = ops_for(&f);
    wpa_conf_init(&c);
    c.update_config = 1;

    CHECK_STR(run(&c, &o, "ADD_NETWORK"), "0");
    run(&c, &o, "SET_NETWORK 0 ssid \"Cafe\"");
    run(&c, &o, "SET_NETWORK 0 key_mgmt NONE");
    CHECK_STR(run(&c, &o, "SET_NETWORK 0 duneos_temp 1"), "OK");
    CHECK_STR(run(&c, &o, "SELECT_NETWORK 0"), "OK");
    CHECK_INT(f.selects, 1);
    CHECK_INT(f.last_temp, 1);
    CHECK_INT(c.net[0].temp, 1);

    CHECK_STR(run(&c, &o, "SAVE_CONFIG"), "OK");
    CHECK_INT(f.saves, 1);
    CHECK_INT(c.net[0].persisted, 0);
    /* Joining it while another network is up forgets the temporary ones, never this one. */
    CHECK_INT(wpa_ctrl_forget_temp_but(&c, 0), 0);
    CHECK_STR(c.net[0].ssid, "Cafe");
    CHECK_STR(run(&c, &o, "ADD_NETWORK"), "1");
    run(&c, &o, "SET_NETWORK 1 ssid \"Bar\"");
    run(&c, &o, "SET_NETWORK 1 key_mgmt NONE");
    run(&c, &o, "SET_NETWORK 1 duneos_temp 1");
    CHECK_INT(wpa_ctrl_forget_temp_but(&c, 1), 1);
    CHECK_STR(c.net[1].ssid, "Bar");
    CHECK_INT(wpa_conf_count(&c), 1);
    CHECK_INT(wpa_ctrl_forget_temp(&c), 1);
    CHECK_INT(wpa_conf_count(&c), 0);
}

static void test_the_wpa_cli_flow_saves_an_open_network(void)
{
    wpa_conf_t c;
    fake_t f = { .connected_id = -1 };
    wpa_ctrl_ops_t o = ops_for(&f);
    wpa_conf_init(&c);
    c.update_config = 1;

    run(&c, &o, "ADD_NETWORK");
    run(&c, &o, "SET_NETWORK 0 ssid \"Cafe\"");
    run(&c, &o, "SET_NETWORK 0 key_mgmt NONE");
    CHECK_STR(run(&c, &o, "SELECT_NETWORK 0"), "OK");
    CHECK_INT(f.last_temp, 0);
    CHECK_STR(run(&c, &o, "SAVE_CONFIG"), "OK");
    CHECK_INT(c.net[0].persisted, 1);
    CHECK_INT(wpa_ctrl_forget_temp(&c), 0);
    CHECK_INT(wpa_conf_count(&c), 1);
}

static void test_a_failed_session_join_leaves_nothing_behind(void)
{
    wpa_conf_t c;
    fake_t f = { .connected_id = -1 };
    wpa_ctrl_ops_t o = ops_for(&f);
    wpa_conf_init(&c);
    run(&c, &o, "ADD_NETWORK");
    run(&c, &o, "SET_NETWORK 0 ssid \"Cafe\"");
    run(&c, &o, "SET_NETWORK 0 key_mgmt NONE");
    run(&c, &o, "SET_NETWORK 0 duneos_temp 1");
    o.select_net = f_select_fail;
    CHECK_STR(run(&c, &o, "SELECT_NETWORK 0"), "FAIL");
    CHECK_INT(wpa_conf_count(&c), 0);
}

static void test_a_saved_network_cannot_be_made_session_only(void)
{
    wpa_conf_t c;
    fake_t f = { .connected_id = -1 };
    wpa_ctrl_ops_t o = ops_for(&f);
    wpa_conf_init(&c);
    c.update_config = 1;
    run(&c, &o, "ADD_NETWORK");
    run(&c, &o, "SET_NETWORK 0 ssid \"Home\"");
    run(&c, &o, "SET_NETWORK 0 psk \"12345678\"");
    CHECK_STR(run(&c, &o, "SAVE_CONFIG"), "OK");
    CHECK_STR(run(&c, &o, "SET_NETWORK 0 duneos_temp 1"), "FAIL");
    CHECK_INT(c.net[0].temp, 0);
}

static void test_save_config_needs_update_config(void)
{
    wpa_conf_t c;
    fake_t f = { .connected_id = -1 };
    wpa_ctrl_ops_t o = ops_for(&f);
    wpa_conf_init(&c);
    CHECK_STR(run(&c, &o, "SAVE_CONFIG"), "FAIL");
    CHECK_INT(f.saves, 0);
    c.update_config = 1;
    CHECK_STR(run(&c, &o, "SAVE_CONFIG"), "OK");
    CHECK_INT(f.saves, 1);
}

static void test_pick_prefers_priority_then_order(void)
{
    wpa_conf_t c;
    fake_t f = { .connected_id = -1 };
    wpa_ctrl_ops_t o = ops_for(&f);
    wpa_conf_init(&c);
    run(&c, &o, "ADD_NETWORK");
    run(&c, &o, "SET_NETWORK 0 ssid \"A\"");
    run(&c, &o, "SET_NETWORK 0 psk \"12345678\"");
    run(&c, &o, "ADD_NETWORK");
    run(&c, &o, "SET_NETWORK 1 ssid \"B\"");
    run(&c, &o, "SET_NETWORK 1 psk \"12345678\"");
    const char *seen[2] = { "A", "B" };
    CHECK_INT(wpa_ctrl_pick(&c, seen, 2), 0);
    run(&c, &o, "SET_NETWORK 1 priority 3");
    CHECK_INT(wpa_ctrl_pick(&c, seen, 2), 1);
    run(&c, &o, "DISABLE_NETWORK 1");
    CHECK_INT(wpa_ctrl_pick(&c, seen, 2), 0);
    CHECK_INT(wpa_ctrl_joinable(&c), 1);
}

static void test_the_command_line_is_wpa_supplicants(void)
{
    wpa_args_t a;
    char *none[] = { "wpa_supplicant" };
    CHECK_INT(wpa_parse_args(1, none, &a), 0);
    CHECK_STR(a.ifname, "wlan0");
    CHECK_STR(a.conf, "");

    char *all[] = { "wpa_supplicant", "-i", "wlan1", "-c", "/tmp/x.conf" };
    CHECK_INT(wpa_parse_args(5, all, &a), 0);
    CHECK_STR(a.ifname, "wlan1");
    CHECK_STR(a.conf, "/tmp/x.conf");

    char *detach[] = { "wpa_supplicant", "-B" };
    CHECK_INT(wpa_parse_args(2, detach, &a), -EINVAL);
    CHECK_INT(a.bad, 'B');
    char *detach_all[] = { "wpa_supplicant", "-B", "-i", "wlan1", "-c", "/tmp/x.conf" };
    CHECK_INT(wpa_parse_args(6, detach_all, &a), -EINVAL);
    CHECK_INT(a.bad, 'B');
    CHECK(strstr(WPA_USAGE, "-B") == NULL);

    char *unknown[] = { "wpa_supplicant", "-x" };
    CHECK_INT(wpa_parse_args(2, unknown, &a), -EINVAL);
    CHECK_INT(a.bad, 'x');
    char *novalue[] = { "wpa_supplicant", "-c" };
    CHECK_INT(wpa_parse_args(2, novalue, &a), -EINVAL);
    CHECK_INT(a.bad, 'c');
    char *operand[] = { "wpa_supplicant", "wlan0" };
    CHECK_INT(wpa_parse_args(2, operand, &a), -EINVAL);
    CHECK_INT(a.bad, '-');
    char *toolong[] = { "wpa_supplicant", "-i", "an-interface-name-too-long" };
    CHECK_INT(wpa_parse_args(3, toolong, &a), -EINVAL);
    CHECK_INT(a.bad, 'i');
}

static void test_scan_results_parse_back_into_rows(void)
{
    wpa_conf_t c;
    fake_t f = { .connected_id = -1 };
    wpa_ctrl_ops_t o = ops_for(&f);
    wpa_conf_init(&c);
    const char *r = run(&c, &o, "SCAN_RESULTS");
    wpa_bss_row_t rows[4];
    CHECK_INT(wpa_scan_parse(r, rows, 4, 0), 1);
    CHECK_STR(rows[0].ssid, "HomeNet");
    CHECK_INT(rows[0].channel, 6);
    CHECK_INT(rows[0].rssi, -50);
    CHECK_INT(rows[0].auth, DUNEOS_WIFI_AUTH_WPA2_PSK);
    CHECK_INT(rows[0].bssid[0], 0xaa);
    CHECK_INT(rows[0].bssid[5], 0x01);
}

static void test_by_ssid_drops_hidden_and_repeated_names(void)
{
    const char *table =
        "bssid / frequency / signal level / flags / ssid\n"
        "aa:00:00:00:00:01\t2437\t-40\t[WPA2-PSK-CCMP][ESS]\tNet\n"
        "aa:00:00:00:00:02\t2412\t-60\t[ESS]\t\n"
        "aa:00:00:00:00:03\t2462\t-70\t[WPA2-PSK-CCMP][ESS]\tNet\n"
        "aa:00:00:00:00:04\t2484\t-80\t[ESS]\tOpen\n";
    wpa_bss_row_t rows[8];
    CHECK_INT(wpa_scan_parse(table, rows, 8, 0), 4);
    CHECK_INT(wpa_scan_parse(table, rows, 8, 1), 2);
    CHECK_STR(rows[0].ssid, "Net");
    CHECK_STR(rows[1].ssid, "Open");
    CHECK_INT(rows[1].channel, 14);
    CHECK_INT(rows[1].auth, 0);
    CHECK_INT(wpa_scan_parse(table, rows, 1, 0), 1);
    CHECK_INT(wpa_scan_parse("garbage\nnot a row\n", rows, 8, 0), 0);
}

static void test_a_full_survey_fits_the_reply(void)
{
    wpa_conf_t c;
    fake_t f = { .connected_id = -1 };
    wpa_ctrl_ops_t o = ops_for(&f);
    o.survey = f_survey_full;
    wpa_conf_init(&c);

    static char reply[WPA_REPLY_MAX + 1];
    int n = wpa_ctrl_exec(&c, &o, "SCAN_RESULTS", reply, sizeof reply);
    CHECK(n > 0 && n <= WPA_REPLY_MAX);
    wpa_bss_row_t rows[DUNEOS_WIFI_SURVEY_MAX];
    CHECK_INT(wpa_scan_parse(reply, rows, DUNEOS_WIFI_SURVEY_MAX, 0), DUNEOS_WIFI_SURVEY_MAX);
}

static const char *s_present[3];

static int fake_exists(const char *path)
{
    for (int i = 0; i < 3; i++)
        if (s_present[i] && strcmp(s_present[i], path) == 0) return 1;
    return 0;
}

static void test_a_failed_migration_still_leaves_the_old_networks_to_join(void)
{
    const char *data = "/data/wpa_supplicant/wpa_supplicant.conf";

    s_present[0] = data;
    s_present[1] = WPA_RUN_CONF;
    s_present[2] = WPA_ETC_CONF;
    CHECK_STR(wpa_conf_source(data, fake_exists), data);

    s_present[0] = NULL;
    CHECK_STR(wpa_conf_source(data, fake_exists), WPA_RUN_CONF);

    s_present[1] = NULL;
    CHECK_STR(wpa_conf_source(data, fake_exists), WPA_ETC_CONF);
}

int main(void)
{
    test_a_full_survey_fits_the_reply();
    test_a_failed_migration_still_leaves_the_old_networks_to_join();
    test_reply_shapes();
    test_get_network_psk_answers_fail_and_never_echoes_it();
    test_list_networks_and_status_name_the_current_one();
    test_scan_results_and_the_passive_survey();
    test_a_session_join_is_never_saved();
    test_the_wpa_cli_flow_saves_an_open_network();
    test_a_failed_session_join_leaves_nothing_behind();
    test_scan_results_parse_back_into_rows();
    test_by_ssid_drops_hidden_and_repeated_names();
    test_save_config_needs_update_config();
    test_pick_prefers_priority_then_order();
    test_a_saved_network_cannot_be_made_session_only();
    test_the_command_line_is_wpa_supplicants();
    return t_report("test_wpa_ctrl");
}
