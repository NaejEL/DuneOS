/*
 * sdk/log/logfmt.c — the syslog line, the one log root, the ring prefixes and the bounded
 * repeat, from the SHIPPED unit. dlog (the writer in every app) and syslogd and logread
 * all go through log_root(), so one test of it covers the three.
 */

#include <stdint.h>
#include <string.h>

#include "duneos/logfmt.h"
#include "tassert.h"

static void test_the_record_of_the_spec(void)
{
    char out[96];
    int n = log_format_line(out, sizeof out, 1767225600, "duneos", "wifi", 7, "msg");
    CHECK_STR(out, "Jan  1 00:00:00 duneos wifi[7]: msg");
    CHECK_INT(n, (int)strlen(out));
}

static void test_dates_and_padding(void)
{
    char out[96];
    log_format_line(out, sizeof out, 0, "h", "t", 1, "m");
    CHECK_STR(out, "Jan  1 00:00:00 h t[1]: m");
    log_format_line(out, sizeof out, 1709164799, "h", "t", 12, "m");
    CHECK_STR(out, "Feb 28 23:59:59 h t[12]: m");
    log_format_line(out, sizeof out, 1709164800, "h", "t", 12, "m");
    CHECK_STR(out, "Feb 29 00:00:00 h t[12]: m");
    log_format_line(out, sizeof out, 1798761599, "h", "t", 3, "m");
    CHECK_STR(out, "Dec 31 23:59:59 h t[3]: m");
}

static void test_empty_host_and_tag_get_names_and_a_long_line_is_cut(void)
{
    char out[96];
    log_format_line(out, sizeof out, 0, "", NULL, 1, NULL);
    CHECK_STR(out, "Jan  1 00:00:00 duneos -[1]: ");

    log_format_line(out, sizeof out, 1767225600, "duneos", "kernel", -1, "boot");
    CHECK_STR(out, "Jan  1 00:00:00 duneos kernel: boot");

    char small[20];
    int n = log_format_line(small, sizeof small, 0, "h", "t", 1, "a long message that does not fit");
    CHECK_INT(n, (int)sizeof small - 1);
    CHECK_INT((int)strlen(small), (int)sizeof small - 1);
}

static void test_one_root_for_every_writer(void)
{
    CHECK_STR(log_root(1), "/sd/var/log");
    CHECK(log_root(0) == NULL);
}

static void test_the_ring_takes_warnings_and_errors_only(void)
{
    CHECK_STR(log_ring_prefix(0), "<3>");
    CHECK_STR(log_ring_prefix(1), "<4>");
    CHECK(log_ring_prefix(2) == NULL);
    CHECK(log_ring_prefix(3) == NULL);
}

static void test_a_fault_streak_is_bounded_over_a_thousand_failures(void)
{
    log_repeat_t r = { 0 };
    int logged = 0;
    for (int i = 0; i < 1000; i++) logged += log_repeat_failed(&r);
    CHECK_INT(logged, LOG_REPEAT_LIMIT);

    CHECK_INT(log_repeat_ok(&r), 1);
    CHECK_INT(log_repeat_ok(&r), 0);
    logged = 0;
    for (int i = 0; i < 1000; i++) logged += log_repeat_failed(&r);
    CHECK_INT(logged, LOG_REPEAT_LIMIT);
}

static void test_a_streak_kept_across_respawns_stays_bounded(void)
{
    uint8_t kept = 0;
    int logged = 0;
    for (int respawn = 0; respawn < 1000; respawn++) {
        log_repeat_t r = { kept };
        logged += log_repeat_failed(&r);
        CHECK(r.streak <= LOG_REPEAT_LIMIT + 1);
        kept = (uint8_t)r.streak;
    }
    CHECK_INT(logged, LOG_REPEAT_LIMIT);

    log_repeat_t r = { kept };
    CHECK_INT(log_repeat_ok(&r), 1);
    CHECK_INT((int)r.streak, 0);
}

int main(void)
{
    test_the_record_of_the_spec();
    test_dates_and_padding();
    test_empty_host_and_tag_get_names_and_a_long_line_is_cut();
    test_one_root_for_every_writer();
    test_the_ring_takes_warnings_and_errors_only();
    test_a_fault_streak_is_bounded_over_a_thousand_failures();
    test_a_streak_kept_across_respawns_stays_bounded();
    return t_report("test_dlog_format");
}
