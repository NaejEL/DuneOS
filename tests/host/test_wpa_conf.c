/*
 * wpa_supplicant.conf: the subset the daemon accepts, what it refuses by name, and the
 * canonical form, from the SHIPPED sdk/net/wpa_conf.c.
 */

#include <errno.h>
#include <stdio.h>
#include <string.h>

#include "duneos/wpa_conf.h"
#include "tassert.h"

static const char TWO[] =
    "ctrl_interface=/run/wpa_supplicant\n"
    "update_config=1\n"
    "\n"
    "network={\n"
    "\tssid=\"HomeNet\"\n"
    "\tpsk=\"fake-secret-one\"\n"
    "\tkey_mgmt=WPA-PSK\n"
    "\tpriority=5\n"
    "}\n"
    "\n"
    "network={\n"
    "\tssid=\"Cafe\"\n"
    "\tkey_mgmt=NONE\n"
    "\tscan_ssid=1\n"
    "\tdisabled=1\n"
    "}\n";

static void test_two_networks_parse(void)
{
    wpa_conf_t c;
    wpa_conf_err_t err;
    CHECK_INT(wpa_conf_parse(TWO, &c, &err), 0);
    CHECK_INT(wpa_conf_count(&c), 2);
    CHECK_INT(c.update_config, 1);
    CHECK_STR(c.net[0].ssid, "HomeNet");
    CHECK_STR(c.net[0].psk, "fake-secret-one");
    CHECK_INT(c.net[0].key_mgmt, WPA_KM_PSK);
    CHECK_INT(c.net[0].priority, 5);
    CHECK_STR(c.net[1].ssid, "Cafe");
    CHECK_INT(c.net[1].key_mgmt, WPA_KM_NONE);
    CHECK_INT(c.net[1].scan_ssid, 1);
    CHECK_INT(c.net[1].disabled, 1);
    CHECK_INT(c.net[0].persisted, 1);
}

static void test_hex_psk_is_accepted_unquoted(void)
{
    char text[256];
    snprintf(text, sizeof text,
             "network={\n\tssid=\"A\"\n\tpsk=%s\n}\n",
             "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef");
    wpa_conf_t c;
    wpa_conf_err_t err;
    CHECK_INT(wpa_conf_parse(text, &c, &err), 0);
    CHECK_INT(wpa_conf_count(&c), 1);
    CHECK_INT((int)strlen(c.net[0].psk), 64);
}

static void test_unsupported_keys_are_refused_by_name_and_line(void)
{
    wpa_conf_t c;
    wpa_conf_err_t err;
    char msg[96];

    CHECK_INT(wpa_conf_parse("network={\n\tssid=\"A\"\n\tpsk=\"12345678\"\n\teap=PEAP\n}\n", &c, &err), -EINVAL);
    wpa_conf_errmsg(&err, msg, sizeof msg);
    CHECK(strstr(msg, "eap") != NULL);
    CHECK(strstr(msg, "line 4") != NULL);

    CHECK_INT(wpa_conf_parse("network={\n\tssid=\"A\"\n\tpsk=\"12345678\"\n\tpairwise=CCMP\n}\n", &c, &err), -EINVAL);
    wpa_conf_errmsg(&err, msg, sizeof msg);
    CHECK(strstr(msg, "pairwise") != NULL);

    CHECK_INT(wpa_conf_parse("country=FR\n", &c, &err), -EINVAL);
}

static void test_a_network_without_ssid_or_key_is_refused(void)
{
    wpa_conf_t c;
    wpa_conf_err_t err;
    CHECK_INT(wpa_conf_parse("network={\n\tpsk=\"12345678\"\n}\n", &c, &err), -EINVAL);
    CHECK_INT(wpa_conf_parse("network={\n\tssid=\"A\"\n}\n", &c, &err), -EINVAL);
    CHECK_INT(wpa_conf_parse("network={\n\tssid=\"A\"\n\tpsk=\"short\"\n}\n", &c, &err), -EINVAL);
}

static void test_an_error_message_never_carries_the_value(void)
{
    wpa_conf_t c;
    wpa_conf_err_t err;
    char msg[96];
    CHECK_INT(wpa_conf_parse("network={\n\tssid=\"A\"\n\tpsk=\"fake-secret-AC7\"\n\teap=fake-secret-AC7\n}\n", &c, &err), -EINVAL);
    wpa_conf_errmsg(&err, msg, sizeof msg);
    CHECK(strstr(msg, "fake-secret-AC7") == NULL);

    CHECK_INT(wpa_conf_parse("fake-secret-AC7\n", &c, &err), -EINVAL);
    wpa_conf_errmsg(&err, msg, sizeof msg);
    CHECK(strstr(msg, "fake-secret-AC7") == NULL);
}

static void test_serialize_round_trips_byte_for_byte(void)
{
    wpa_conf_t c;
    wpa_conf_err_t err;
    char out[WPA_CONF_BUF_SIZE];
    CHECK_INT(wpa_conf_parse(TWO, &c, &err), 0);
    int n = wpa_conf_serialize(&c, out, sizeof out);
    CHECK(n > 0);

    wpa_conf_t c2;
    char out2[WPA_CONF_BUF_SIZE];
    CHECK_INT(wpa_conf_parse(out, &c2, &err), 0);
    CHECK_INT(wpa_conf_serialize(&c2, out2, sizeof out2), n);
    CHECK_STR(out2, out);
    CHECK(strstr(out, "network={") != NULL);
    CHECK(strstr(out, "\tssid=\"HomeNet\"") != NULL);
}

static void test_get_network_refuses_the_psk(void)
{
    wpa_conf_t c;
    wpa_conf_err_t err;
    char v[WPA_PSK_CAP + 4];
    CHECK_INT(wpa_conf_parse(TWO, &c, &err), 0);
    CHECK_INT(wpa_net_get(&c.net[0], "psk", v, sizeof v), -EPERM);
    CHECK_INT(wpa_net_get(&c.net[0], "ssid", v, sizeof v), 0);
    CHECK_STR(v, "\"HomeNet\"");
}

static void test_a_session_network_is_not_serialized(void)
{
    wpa_conf_t c;
    wpa_conf_err_t err;
    char out[WPA_CONF_BUF_SIZE];
    CHECK_INT(wpa_conf_parse(TWO, &c, &err), 0);
    int id = wpa_conf_add(&c);
    CHECK(id >= 0);
    CHECK_INT(wpa_net_set(&c.net[id], "ssid", "\"Guest\""), 0);
    CHECK_INT(wpa_net_set(&c.net[id], "key_mgmt", "NONE"), 0);
    c.net[id].temp = 1;
    CHECK(wpa_conf_serialize(&c, out, sizeof out) > 0);
    CHECK(strstr(out, "Guest") == NULL);
}

int main(void)
{
    test_two_networks_parse();
    test_hex_psk_is_accepted_unquoted();
    test_unsupported_keys_are_refused_by_name_and_line();
    test_a_network_without_ssid_or_key_is_refused();
    test_an_error_message_never_carries_the_value();
    test_serialize_round_trips_byte_for_byte();
    test_get_network_refuses_the_psk();
    test_a_session_network_is_not_serialized();
    return t_report("test_wpa_conf");
}
