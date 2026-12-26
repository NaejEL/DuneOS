/*
 * test_bala_log.c — the telemetry line (apps/user/bala/bala_log.c).
 */
#include "bala_log.h"
#include "tassert.h"

#include <errno.h>
#include <string.h>

static bala_snap_t sample(float tilt)
{
    bala_snap_t s;
    memset(&s, 0, sizeof(s));
    s.mode = BALA_RUN;
    s.motors_on = true;
    s.calibrated = true;
    s.tilt_deg = tilt;
    s.trim_deg = -1.5f;
    s.heading_deg = 12.34f;
    s.pos_m = 0.05f;
    s.vel_mps = -0.2f;
    s.out_l = 0.5f;
    s.out_r = -0.25f;
    s.dt_us = 10000;
    s.dt_max_us = 10450;
    s.overruns = 3;
    s.i2c_err = 1;
    return s;
}

static void test_line_content(void)
{
    char b[BALA_LOG_LINE_MAX];
    bala_snap_t s = sample(1.25f);
    int n = bala_log_line(&s, b, sizeof(b));
    CHECK(n > 0 && (size_t)n == strlen(b));
    CHECK(strstr(b, "mode=RUN") != NULL);
    CHECK(strstr(b, "motors=on") != NULL);
    CHECK(strstr(b, "tilt=+001.25") != NULL);
    CHECK(strstr(b, "trim=-01.50") != NULL);
    CHECK(strstr(b, "heading=+012.34") != NULL);
    CHECK(strstr(b, "pos_m=+00.05") != NULL);
    CHECK(strstr(b, "vel=-0.20") != NULL);
    CHECK(strstr(b, "out_l=+0.50") != NULL);
    CHECK(strstr(b, "out_r=-0.25") != NULL);
    CHECK(strstr(b, "dt_max_us=10450") != NULL);
    CHECK(strstr(b, "overruns=00003") != NULL);
    CHECK(strstr(b, "i2c_err=00001") != NULL);
    CHECK(strstr(b, "calib=ok") != NULL);
    CHECK(b[n - 1] == '\n');
}

static void test_line_is_fixed_width(void)
{
    char a[BALA_LOG_LINE_MAX], b[BALA_LOG_LINE_MAX];
    bala_snap_t s1 = sample(1.25f), s2 = sample(-38.5f);
    s2.mode = BALA_FALLEN;
    s2.motors_on = false;
    s2.out_l = -1.0f;
    s2.overruns = 99;
    CHECK_INT(bala_log_line(&s1, a, sizeof(a)), bala_log_line(&s2, b, sizeof(b)));
    CHECK(strstr(b, "motors=off") != NULL);
}

static void test_line_stays_fixed_width_for_huge_values(void)
{
    char a[BALA_LOG_LINE_MAX], b[BALA_LOG_LINE_MAX];
    bala_snap_t s1 = sample(1.25f), s2 = sample(1.25f);
    s2.heading_deg = -5000.0f;
    s2.pos_m = 250.0f;
    s2.tilt_deg = 1500.0f;
    CHECK_INT(bala_log_line(&s1, a, sizeof(a)), bala_log_line(&s2, b, sizeof(b)));
    CHECK(strstr(b, "heading=-999.99") != NULL);
}

static void test_line_counters_saturate(void)
{
    char b[BALA_LOG_LINE_MAX];
    bala_snap_t s = sample(0.0f);
    s.overruns = 4000000000u;
    CHECK(bala_log_line(&s, b, sizeof(b)) > 0);
    CHECK(strstr(b, "overruns=99999") != NULL);
}

static void test_line_carries_the_remote_fields_at_a_fixed_width(void)
{
    static const char *const names[4] = { "remote=off  ", "remote=wait ", "remote=on   ", "remote=drive" };
    char first[BALA_LOG_LINE_MAX];
    int width = -1;
    for (int code = 0; code < 4; code++) {
        char b[BALA_LOG_LINE_MAX];
        bala_snap_t s = sample(1.25f);
        s.remote = (uint8_t)code;
        s.rcmd = 7;
        s.rrej = 12;
        int n = bala_log_line(&s, b, sizeof(b));
        CHECK(n > 0);
        CHECK(strstr(b, names[code]) != NULL);
        CHECK(strstr(b, "rcmd=00007") != NULL);
        CHECK(strstr(b, "rrej=00012") != NULL);
        if (width < 0) {
            width = n;
            memcpy(first, b, sizeof(first));
        }
        CHECK_INT(n, width);
    }
    bala_snap_t big = sample(1.25f);
    big.remote = 3;
    big.rcmd = 4000000000u;
    big.rrej = 4000000000u;
    char b[BALA_LOG_LINE_MAX];
    CHECK_INT(bala_log_line(&big, b, sizeof(b)), width);
    CHECK(strstr(b, "rcmd=99999") != NULL);
    CHECK(strstr(b, "rrej=99999") != NULL);
}

static void test_line_too_small(void)
{
    char b[20];
    bala_snap_t s = sample(0.0f);
    CHECK_INT(bala_log_line(&s, b, sizeof(b)), -ENOSPC);
}

static void test_line_names_the_led_state_in_a_fixed_width(void)
{
    static const char *const names[] = { "fault", "fallen", "wheel", "calib", "arming", "drive", "balance",
                                         "ready", "off" };
    char first[BALA_LOG_LINE_MAX];
    bala_snap_t s = sample(1.25f);
    s.led = names[0];
    int width = bala_log_line(&s, first, sizeof(first));
    CHECK(width > 0 && width < BALA_LOG_LINE_MAX - 1);
    for (unsigned i = 0; i < sizeof(names) / sizeof(names[0]); i++) {
        char b[BALA_LOG_LINE_MAX], want[24];
        s.led = names[i];
        CHECK_INT(bala_log_line(&s, b, sizeof(b)), width);
        snprintf(want, sizeof(want), "led=%-7s\n", names[i]);
        CHECK(strcmp(b + width - strlen(want), want) == 0);
        CHECK_INT((int)strlen(b), width);
    }
    char b[BALA_LOG_LINE_MAX];
    s.led = NULL;
    CHECK_INT(bala_log_line(&s, b, sizeof(b)), width);
    CHECK(strstr(b, "led=off    \n") != NULL);
    CHECK(strstr(b, "calib=ok led=") != NULL);
}

int main(void)
{
    test_line_names_the_led_state_in_a_fixed_width();
    test_line_content();
    test_line_is_fixed_width();
    test_line_stays_fixed_width_for_huge_values();
    test_line_counters_saturate();
    test_line_carries_the_remote_fields_at_a_fixed_width();
    test_line_too_small();
    return t_report("test_bala_log");
}
