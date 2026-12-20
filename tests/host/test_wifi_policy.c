/*
 * apps/system/wifi_daemon/wifi_policy.c as shipped: what a connect failing with ENETDOWN
 * means, and the rules of a temporary (session-only, open-network) join.
 */
#include <errno.h>
#include <string.h>

#include "duneos/wifi.h"
#include "tassert.h"
#include "wifi_policy.h"

static size_t scan_blob(uint8_t *blob, const char *ssid, uint8_t auth)
{
    duneos_wifi_ap_t ap;
    memset(&ap, 0, sizeof(ap));
    strcpy(ap.ssid, ssid);
    ap.authmode = auth;
    blob[0] = 7;
    blob[1] = 1;
    memcpy(blob + 2, &ap, sizeof(ap));
    return 2 + sizeof(ap);
}

static void test_a_connect_failing_with_enetdown_is_a_user_disconnect(void)
{
    wp_state_t a, b;
    wp_init(&a);
    wp_init(&b);
    a.connected = b.connected = true;
    a.backoff_s = b.backoff_s = 40;

    wp_user_disconnect(&a);
    CHECK_INT(wp_connect_failed(&b, ENETDOWN, false), WP_NO_RETRY);
    CHECK(memcmp(&a, &b, sizeof(a)) == 0);
    CHECK(b.user_disconnected);
    CHECK(!b.connected);
    CHECK(!wp_auto_connect_allowed(&b, 3));

    b.user_disconnected = false;
    CHECK(wp_auto_connect_allowed(&b, 3));
    CHECK(!wp_auto_connect_allowed(&b, 0));
}

static void test_any_other_failure_of_a_saved_network_is_retried_with_backoff(void)
{
    wp_state_t st;
    wp_init(&st);
    CHECK_INT(wp_connect_failed(&st, ETIMEDOUT, false), WP_RETRY_BACKOFF);
    CHECK(!st.user_disconnected);
}

static void test_a_temporary_join_asks_for_no_password_and_is_never_saved(void)
{
    uint8_t blob[2 + sizeof(duneos_wifi_ap_t)];
    size_t len = scan_blob(blob, "peer-open", 0);

    CHECK_INT(wp_temp_join_check(blob, len, "peer-open"), 0);
    CHECK_INT(wp_temp_join_check(NULL, 0, "peer-open"), 0);

    wp_state_t st;
    wp_init(&st);
    wp_connected(&st, "peer-open");
    CHECK(st.connected);
    CHECK(st.temp_active);
    CHECK_STR(st.temp_ssid, "peer-open");
    CHECK(!st.user_disconnected);
}

static void test_a_temporary_join_is_not_retried_after_a_failure_a_disconnect_or_a_lost_link(void)
{
    wp_state_t st;
    wp_init(&st);

    CHECK_INT(wp_connect_failed(&st, ETIMEDOUT, true), WP_NO_RETRY);
    CHECK(!st.temp_active);

    wp_connected(&st, "peer-open");
    wp_link_lost(&st);
    CHECK(!st.temp_active);
    CHECK_STR(st.temp_ssid, "");
    CHECK(!st.connected);

    wp_connected(&st, "peer-open");
    wp_user_disconnect(&st);
    CHECK(!st.temp_active);
    CHECK_STR(st.temp_ssid, "");
    CHECK(st.user_disconnected);
    CHECK(!wp_auto_connect_allowed(&st, 2));

    wp_connected(&st, "peer-open");
    wp_connected(&st, NULL);
    CHECK(!st.temp_active);
}

static void test_a_temporary_join_is_refused_for_a_network_the_scan_lists_secured(void)
{
    uint8_t blob[2 + sizeof(duneos_wifi_ap_t)];
    size_t len = scan_blob(blob, "home", 3);

    CHECK_INT(wp_temp_join_check(blob, len, "home"), -EACCES);
    CHECK_INT(wp_temp_join_check(blob, len, "elsewhere"), 0);
    CHECK_INT(wp_temp_join_check(blob, 1, "home"), 0);
    blob[1] = 200;
    CHECK_INT(wp_temp_join_check(blob, len, "home"), -EACCES);

    CHECK_INT(wp_temp_join_check(blob, len, ""), -EINVAL);
    CHECK_INT(wp_temp_join_check(blob, len, NULL), -EINVAL);
    char long_ssid[40];
    memset(long_ssid, 'x', sizeof(long_ssid));
    long_ssid[33] = '\0';
    CHECK_INT(wp_temp_join_check(blob, len, long_ssid), -EINVAL);
}

int main(void)
{
    test_a_connect_failing_with_enetdown_is_a_user_disconnect();
    test_any_other_failure_of_a_saved_network_is_retried_with_backoff();
    test_a_temporary_join_asks_for_no_password_and_is_never_saved();
    test_a_temporary_join_is_not_retried_after_a_failure_a_disconnect_or_a_lost_link();
    test_a_temporary_join_is_refused_for_a_network_the_scan_lists_secured();
    return t_report("test_wifi_policy");
}
