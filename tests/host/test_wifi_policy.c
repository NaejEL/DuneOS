/*
 * apps/system/wpa_supplicant/wifi_policy.c as shipped: what a connect failing with ENETDOWN
 * means, and the rules of a temporary (session-only, open-network) join.
 */
#include <errno.h>
#include <stdbool.h>
#include <string.h>

#include "duneos/net.h"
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

static int g_scans, g_connects, g_flag_reads;
static bool g_iface_up;

static bool fake_iface_up(void *ctx)
{
    (void)ctx;
    g_flag_reads++;
    return g_iface_up;
}

static void test_a_link_lost_while_the_interface_is_down_publishes_down_and_stays_down(void)
{
    for (int nknown = 0; nknown <= 2; nknown++) {
        wp_state_t st;
        wp_init(&st);
        wp_connected(&st, NULL);
        CHECK_INT(wp_on_link_lost(&st, false, nknown), WP_PUB_DOWN);
        CHECK(st.user_disconnected);
        CHECK(!wp_auto_connect_allowed(&st, nknown));

        st.user_disconnected = false;
        CHECK_INT(wp_auto_connect_allowed(&st, nknown), nknown > 0);
    }
}

static void test_a_link_lost_with_the_interface_up_and_a_saved_network_is_connecting(void)
{
    wp_state_t st;
    wp_init(&st);
    wp_connected(&st, NULL);
    CHECK_INT(wp_on_link_lost(&st, true, 1), WP_PUB_CONNECTING);
    CHECK(!st.user_disconnected);
    CHECK(wp_auto_connect_allowed(&st, 1));

    wp_connected(&st, NULL);
    CHECK_INT(wp_on_link_lost(&st, true, 0), WP_PUB_DOWN);
}

static void test_a_status_request_with_the_link_gone_and_the_interface_down_reads_down(void)
{
    wp_state_t st;
    wp_init(&st);
    CHECK_INT(wp_status_idle(&st, true, 2), WP_PUB_CONNECTING);
    CHECK_INT(wp_status_idle(&st, false, 2), WP_PUB_DOWN);
    CHECK(st.user_disconnected);
    CHECK(!wp_auto_connect_allowed(&st, 2));
}

static void test_bringing_the_interface_up_alone_does_not_allow_an_auto_connect(void)
{
    wp_state_t st;
    wp_init(&st);
    wp_iface_down(&st);
    CHECK_INT(wp_status_idle(&st, true, 2), WP_PUB_DOWN);
    CHECK(!wp_auto_connect_allowed(&st, 2));
    g_iface_up = true;
    CHECK_INT(wp_timeout_step(&st, 2, fake_iface_up, NULL), WP_ACT_NONE);

    st.user_disconnected = false;
    st.backoff_s = 5;
    st.retry_wakeups = 0;
    CHECK_INT(wp_timeout_step(&st, 2, fake_iface_up, NULL), WP_ACT_AUTO_CONNECT);
}

static void test_twenty_timeouts_with_the_interface_down_attempt_no_scan_and_no_connect(void)
{
    wp_state_t st;
    wp_init(&st);
    g_scans = g_connects = g_flag_reads = 0;
    g_iface_up = false;
    for (int i = 0; i < 20; i++) {
        wp_action_t a = wp_timeout_step(&st, 3, fake_iface_up, NULL);
        if (a == WP_ACT_AUTO_CONNECT) {
            g_scans++;
            g_connects++;
        }
    }
    CHECK_INT(g_scans, 0);
    CHECK_INT(g_connects, 0);
    CHECK(st.user_disconnected);
    CHECK_INT(g_flag_reads, 1);
}

static void test_an_idle_timeout_with_the_interface_up_still_auto_connects_after_the_backoff(void)
{
    wp_state_t st;
    wp_init(&st);
    g_iface_up = true;
    wp_connected(&st, NULL);
    wp_on_link_lost(&st, true, 1);
    CHECK_INT(wp_timeout_step(&st, 1, fake_iface_up, NULL), WP_ACT_AUTO_CONNECT);
    st.retry_wakeups = 2;
    CHECK_INT(wp_timeout_step(&st, 1, fake_iface_up, NULL), WP_ACT_NONE);
    CHECK_INT(wp_timeout_step(&st, 1, fake_iface_up, NULL), WP_ACT_NONE);
    CHECK_INT(wp_timeout_step(&st, 1, fake_iface_up, NULL), WP_ACT_AUTO_CONNECT);
}

static void test_a_radio_release_clears_if_up_but_auto_connect_resumes(void)
{
    wp_state_t st;
    wp_init(&st);
    CHECK_INT(wp_iface_up_from_flags(0), 1);
    CHECK_INT(wp_iface_up_from_flags(DUNEOS_IFF_UP), 1);
    CHECK_INT(wp_iface_up_from_flags(DUNEOS_IFF_ADMIN_DOWN), 0);
    CHECK_INT(wp_iface_up_from_flags(DUNEOS_IFF_ADMIN_DOWN | DUNEOS_IFF_UP), 0);

    wp_connected(&st, NULL);
    CHECK_INT(wp_on_link_lost(&st, wp_iface_up_from_flags(0), 1), WP_PUB_CONNECTING);
    CHECK_INT(wp_auto_connect_allowed(&st, 1), 1);
}

static void test_down_up_reconnect_and_a_daemon_restart_follow_the_user(void)
{
    wp_state_t st;
    wp_init(&st);
    wp_connected(&st, NULL);
    CHECK_INT(wp_on_link_lost(&st, wp_iface_up_from_flags(DUNEOS_IFF_ADMIN_DOWN), 1), WP_PUB_DOWN);
    CHECK_INT(wp_auto_connect_allowed(&st, 1), 0);
    CHECK_INT(wp_status_idle(&st, wp_iface_up_from_flags(0), 1), WP_PUB_DOWN);
    CHECK_INT(wp_auto_connect_allowed(&st, 1), 0);
    st.user_disconnected = false;
    CHECK_INT(wp_auto_connect_allowed(&st, 1), 1);

    wp_state_t fresh;
    wp_init(&fresh);
    CHECK_INT(wp_status_idle(&fresh, wp_iface_up_from_flags(0), 1), WP_PUB_CONNECTING);
    CHECK_INT(wp_auto_connect_allowed(&fresh, 1), 1);
    wp_init(&fresh);
    CHECK_INT(wp_status_idle(&fresh, wp_iface_up_from_flags(DUNEOS_IFF_ADMIN_DOWN), 1), WP_PUB_DOWN);
    CHECK_INT(wp_auto_connect_allowed(&fresh, 1), 0);
}

/* The daemon's loop under a clock of its own: a request every `period` ms (0: none), a saved network
 * in reach that a round joins at once. */
static wp_state_t s_loop_st;
enum { MINUTE_MS = 60000 };
static uint32_t   s_from, s_clock, s_period, s_next_request, s_joined_at;
static int        s_answered, s_rounds;

static uint32_t loop_now(void) { return s_clock; }

static bool loop_serve(uint32_t wait_ms)
{
    if (s_period && s_next_request - s_clock <= wait_ms) {
        s_clock = s_next_request;
        s_next_request += s_period;
        s_answered++;
        wp_status_idle(&s_loop_st, true, 1);
        return true;
    }
    s_clock += wait_ms;
    return false;
}

static void loop_round(void)
{
    if (s_clock - s_from <= MINUTE_MS) s_rounds++;
    if (!s_loop_st.connected && wp_timeout_step(&s_loop_st, 1, NULL, NULL) == WP_ACT_AUTO_CONNECT) {
        s_joined_at = s_clock;
        wp_connected(&s_loop_st, NULL);
    }
}

static const wp_loop_ops_t s_loop_ops = { loop_now, loop_serve, loop_round };

static void loop_run(uint32_t from, uint32_t period, int retry_wakeups)
{
    wp_init(&s_loop_st);
    s_loop_st.retry_wakeups = (uint32_t)retry_wakeups;
    s_from = s_clock = from;
    s_period = period;
    s_next_request = from + period;
    s_joined_at = from;
    s_answered = s_rounds = 0;
    uint32_t round_at = from + WP_ROUND_MS;
    while (s_clock - from <= MINUTE_MS) wp_loop_step(&round_at, &s_loop_ops);
}

static void test_a_request_every_second_delays_no_timed_duty(void)
{
    static const uint32_t from[] = { 0, UINT32_MAX - 7000u };     /* and across the clock's wrap */
    for (int i = 0; i < 2; i++) {
        loop_run(from[i], 1000, 0);
        CHECK(s_loop_st.connected);
        CHECK_INT(s_joined_at - from[i], WP_ROUND_MS);
        CHECK_INT(s_rounds, MINUTE_MS / WP_ROUND_MS);             /* ntpd and the look at the link too */
        CHECK(s_answered >= MINUTE_MS / 1000 - 1);

        loop_run(from[i], 1000, 2);                               /* a retry waits its own pause, no more */
        CHECK_INT(s_joined_at - from[i], 3 * WP_ROUND_MS);

        loop_run(from[i], 1, 0);
        CHECK_INT(s_joined_at - from[i], WP_ROUND_MS);

        loop_run(from[i], 0, 0);
        CHECK_INT(s_joined_at - from[i], WP_ROUND_MS);
        CHECK_INT(s_rounds, MINUTE_MS / WP_ROUND_MS);
    }
}

int main(void)
{
    test_a_request_every_second_delays_no_timed_duty();
    test_a_radio_release_clears_if_up_but_auto_connect_resumes();
    test_down_up_reconnect_and_a_daemon_restart_follow_the_user();
    test_a_link_lost_while_the_interface_is_down_publishes_down_and_stays_down();
    test_a_link_lost_with_the_interface_up_and_a_saved_network_is_connecting();
    test_a_status_request_with_the_link_gone_and_the_interface_down_reads_down();
    test_bringing_the_interface_up_alone_does_not_allow_an_auto_connect();
    test_twenty_timeouts_with_the_interface_down_attempt_no_scan_and_no_connect();
    test_an_idle_timeout_with_the_interface_up_still_auto_connects_after_the_backoff();
    test_a_connect_failing_with_enetdown_is_a_user_disconnect();
    test_any_other_failure_of_a_saved_network_is_retried_with_backoff();
    test_a_temporary_join_asks_for_no_password_and_is_never_saved();
    test_a_temporary_join_is_not_retried_after_a_failure_a_disconnect_or_a_lost_link();
    test_a_temporary_join_is_refused_for_a_network_the_scan_lists_secured();
    return t_report("test_wifi_policy");
}
