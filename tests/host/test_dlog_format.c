/*
 * sdk/log/logfmt.c — the syslog line, the one log root, the ring prefixes, the rotation and
 * the bounded repeat, from the SHIPPED unit. dlog (the writer in every app), syslogd and
 * logread all go through it.
 */

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "duneos/logfmt.h"
#include "tassert.h"

/* The record as dlog and syslogd write it: the head, then the message, cut at cap - 1. */
static int log_format_line(char *out, size_t cap, uint32_t t, const char *host, const char *who,
                           const char *msg)
{
    int n = log_stamp(out, cap, t, host, who);
    snprintf(out + n, cap - (size_t)n, "%s", msg);
    return (int)strlen(out);
}

static void test_the_record_of_the_spec(void)
{
    char out[96];
    int n = log_format_line(out, sizeof out, 1767225600u, "duneos", "wifi[7]", "msg");
    CHECK_STR(out, "Jan  1 00:00:00 duneos wifi[7]: msg");
    CHECK_INT(n, (int)strlen(out));
}

static void test_dates_and_padding(void)
{
    char out[96];
    log_format_line(out, sizeof out, 0, "h", "t[1]", "m");
    CHECK_STR(out, "Jan  1 00:00:00 h t[1]: m");
    log_format_line(out, sizeof out, 1709164799u, "h", "t[12]", "m");
    CHECK_STR(out, "Feb 28 23:59:59 h t[12]: m");
    log_format_line(out, sizeof out, 1709164800u, "h", "t[12]", "m");
    CHECK_STR(out, "Feb 29 00:00:00 h t[12]: m");
    log_format_line(out, sizeof out, 1798761599u, "h", "t[3]", "m");
    CHECK_STR(out, "Dec 31 23:59:59 h t[3]: m");
}

static void test_a_kernel_line_has_no_pid_and_a_long_line_is_cut(void)
{
    char out[96];
    log_format_line(out, sizeof out, 1767225600u, "duneos", "kernel", "boot");
    CHECK_STR(out, "Jan  1 00:00:00 duneos kernel: boot");

    char small[20];
    int n = log_format_line(small, sizeof small, 0, "h", "t[1]", "a long message that does not fit");
    CHECK_INT(n, (int)sizeof small - 1);
    CHECK_INT((int)strlen(small), (int)sizeof small - 1);
}

static void test_slurp_of_a_missing_file_is_empty(void)
{
    char buf[8] = "junk";
    CHECK_INT((int)log_slurp("/nonexistent/duneos-x", buf, sizeof buf), -1);
    CHECK_STR(buf, "");
}

static void test_the_host_is_one_word(void)
{
    char host[32];
    log_read_host(host, sizeof host);
    CHECK(host[0] != '\0');
    CHECK(strpbrk(host, " \t\r\n") == NULL);
}

static int exists(const char *p)
{
    return access(p, F_OK) == 0;
}

static void touch(const char *p, const char *text)
{
    FILE *f = fopen(p, "w");
    if (f) {
        fputs(text, f);
        fclose(f);
    }
}

static void test_rotation_keeps_the_newest_and_drops_the_oldest(void)
{
    char dir[] = "/tmp/dlogfmt_XXXXXX";
    if (!mkdtemp(dir)) return;
    char p[96], p0[100], p1[100], p2[100];
    snprintf(p, sizeof p, "%s/a.log", dir);
    snprintf(p0, sizeof p0, "%s.0", p);
    snprintf(p1, sizeof p1, "%s.1", p);
    snprintf(p2, sizeof p2, "%s.2", p);

    touch(p, "one");
    CHECK_INT(log_rotate(p, 2), 0);
    CHECK(!exists(p));
    CHECK(exists(p0));

    touch(p, "two");
    CHECK_INT(log_rotate(p, 2), 0);
    CHECK(exists(p0) && exists(p1));

    touch(p, "three");
    CHECK_INT(log_rotate(p, 2), 0);
    CHECK(exists(p0) && exists(p1) && !exists(p2));
    char buf[8] = { 0 };
    FILE *f = fopen(p1, "r");
    CHECK(f != NULL);
    if (f) {
        CHECK(fgets(buf, sizeof buf, f) != NULL);
        fclose(f);
    }
    CHECK_STR(buf, "two");

    touch(p, "four");
    CHECK_INT(log_rotate(p, 0), 0);
    CHECK(!exists(p));

    unlink(p0);
    unlink(p1);
    rmdir(dir);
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
    test_a_kernel_line_has_no_pid_and_a_long_line_is_cut();
    test_slurp_of_a_missing_file_is_empty();
    test_the_host_is_one_word();
    test_rotation_keeps_the_newest_and_drops_the_oldest();
    test_a_fault_streak_is_bounded_over_a_thousand_failures();
    test_a_streak_kept_across_respawns_stays_bounded();
    return t_report("test_dlog_format");
}
