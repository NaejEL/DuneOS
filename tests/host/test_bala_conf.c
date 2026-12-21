/*
 * test_bala_conf.c — the bala.conf parser and writer (apps/user/bala/bala_conf.c).
 */
#include "bala_conf.h"
#include "tassert.h"

#include <errno.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>

static bool same(const bala_conf_t *a, const bala_conf_t *b)
{
    return a->rate_hz == b->rate_hz && a->frame.fwd == b->frame.fwd && a->frame.up == b->frame.up &&
           a->frame.gyro_sign == b->frame.gyro_sign && a->frame.yaw_sign == b->frame.yaw_sign &&
           a->frame.motor_sign == b->frame.motor_sign && a->frame.swap == b->frame.swap &&
           a->est == b->est && a->learn_trim == b->learn_trim && a->trim_mdeg == b->trim_mdeg &&
           a->v_cmd_mmps == b->v_cmd_mmps && a->w_cmd_mrads == b->w_cmd_mrads &&
           a->dz_factor_milli == b->dz_factor_milli && a->cmd_timeout_ms == b->cmd_timeout_ms && a->remote == b->remote &&
           a->remote_port == b->remote_port && a->leds == b->leds && a->led_brightness == b->led_brightness;
}

static void test_defaults_and_empty(void)
{
    bala_conf_t c = bala_conf_default(), d = bala_conf_default();
    CHECK_INT(bala_conf_parse(&c, ""), 0);
    CHECK(same(&c, &d));
    CHECK_INT(bala_conf_parse(&c, "# only a comment\n\n   \n"), 0);
    CHECK(same(&c, &d));
}

static void test_keys_apply(void)
{
    bala_conf_t c = bala_conf_default();
    const char *txt =
        "rate = 120\nfwd = -z\nup = +y\ngyro_sign = -1\nyaw_sign = -1\nmotor_sign = -1\n"
        "swap = 1\nest = kalman\nlearn_trim = 0\ntrim = -1.5\nv_cmd_max = 0.6\n"
        "w_cmd_max = 3\ndz_factor = 1.125\ncmd_timeout = 500\n";
    CHECK_INT(bala_conf_parse(&c, txt), 0);
    CHECK_INT(c.rate_hz, 120);
    CHECK_INT(c.frame.fwd, -3);
    CHECK_INT(c.frame.up, 2);
    CHECK_INT(c.frame.gyro_sign, -1);
    CHECK_INT(c.frame.yaw_sign, -1);
    CHECK_INT(c.frame.motor_sign, -1);
    CHECK_INT(c.frame.swap, 1);
    CHECK_INT(c.est, BALA_EST_KALMAN);
    CHECK(!c.learn_trim);
    CHECK_INT(c.trim_mdeg, -1500);
    CHECK_INT(c.v_cmd_mmps, 600);
    CHECK_INT(c.w_cmd_mrads, 3000);
    CHECK_INT(c.dz_factor_milli, 1125);
    CHECK_INT(c.cmd_timeout_ms, 500);
}

static void test_unknown_keys_are_ignored(void)
{
    bala_conf_t c = bala_conf_default(), d = bala_conf_default();
    CHECK_INT(bala_conf_parse(&c, "colour = blue\nrate = 100\n"), 0);
    CHECK(same(&c, &d));
}

static void test_out_of_range_keeps_the_default(void)
{
    bala_conf_t c = bala_conf_default(), d = bala_conf_default();
    const char *txt =
        "rate = 49\nrate = 201\nrate = 100.5\ntrim = 10.5\nv_cmd_max = 0.04\nv_cmd_max = 1.1\n"
        "w_cmd_max = 5\ndz_factor = 0.4\ndz_factor = 3.1\ncmd_timeout = 99\ncmd_timeout = 2001\n"
        "swap = 2\nlearn_trim = 5\ngyro_sign = 2\nest = other\nfwd = w\n";
    CHECK_INT(bala_conf_parse(&c, txt), 16);
    CHECK(same(&c, &d));
}

static void test_bad_syntax(void)
{
    bala_conf_t c = bala_conf_default();
    CHECK_INT(bala_conf_parse(&c, "rate\nrate = abc\ntrim = 1.2345\ntrim = 1.\ntrim = --1\n"), 5);
    char longline[200];
    memset(longline, 'a', sizeof(longline));
    memcpy(longline, "rate = ", 7);
    longline[sizeof(longline) - 1] = '\0';
    CHECK_INT(bala_conf_parse(&c, longline), 1);
    CHECK_INT(c.rate_hz, 100);
}

static void test_equal_axes_are_refused(void)
{
    bala_conf_t c = bala_conf_default();
    CHECK(bala_conf_parse(&c, "fwd = x\nup = x\n") > 0);
    CHECK(bala_frame_valid(&c.frame));
    CHECK_INT(c.frame.fwd, 2);
    CHECK_INT(c.frame.up, 3);
}

static void test_motors_key_has_no_effect(void)
{
    bala_conf_t c = bala_conf_default(), d = bala_conf_default();
    CHECK_INT(bala_conf_parse(&c, "motors = 1\nmotors_enabled = 1\nenable = 1\n"), 0);
    CHECK(same(&c, &d));
}

static void test_crlf_and_spacing(void)
{
    bala_conf_t c = bala_conf_default();
    CHECK_INT(bala_conf_parse(&c, "  rate\t=   75  \r\ntrim=0.1\r\n"), 0);
    CHECK_INT(c.rate_hz, 75);
    CHECK_INT(c.trim_mdeg, 100);
}

static void test_round_trip(void)
{
    bala_conf_t c = bala_conf_default();
    c.rate_hz = 60;
    c.frame.fwd = -3;
    c.frame.up = 1;
    c.frame.gyro_sign = -1;
    c.frame.swap = 1;
    c.est = BALA_EST_KALMAN;
    c.learn_trim = false;
    c.trim_mdeg = -2300;
    c.v_cmd_mmps = 75;
    c.w_cmd_mrads = 3999;
    c.dz_factor_milli = 501;
    c.cmd_timeout_ms = 2000;
    c.leds = false;
    c.led_brightness = 73;
    char buf[BALA_CONF_TEXT_MAX];
    int n = bala_conf_write(&c, buf, sizeof(buf));
    CHECK(n > 0 && (size_t)n == strlen(buf));
    bala_conf_t back = bala_conf_default();
    CHECK_INT(bala_conf_parse(&back, buf), 0);
    CHECK(same(&back, &c));

    bala_conf_t def = bala_conf_default(), back2 = bala_conf_default();
    back2.rate_hz = 77;
    n = bala_conf_write(&def, buf, sizeof(buf));
    CHECK(n > 0);
    CHECK_INT(bala_conf_parse(&back2, buf), 0);
    CHECK(same(&back2, &def));
}

static void test_led_keys(void)
{
    bala_conf_t c = bala_conf_default();
    CHECK(c.leds);
    CHECK_INT(c.led_brightness, 40);
    CHECK_INT(bala_conf_parse(&c, "leds = 0\nled_brightness = 100\n"), 0);
    CHECK(!c.leds);
    CHECK_INT(c.led_brightness, 100);
    CHECK_INT(bala_conf_parse(&c, "leds = 1\nled_brightness = 1\n"), 0);
    CHECK(c.leds);
    CHECK_INT(c.led_brightness, 1);

    const char *bad[] = { "led_brightness = 0\n", "led_brightness = 101\n", "led_brightness = 40.5\n",
                          "led_brightness = -3\n", "led_brightness = x\n", "leds = 2\n", "leds = yes\n",
                          "leds = -1\n" };
    for (unsigned i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
        bala_conf_t k = bala_conf_default();
        k.leds = false;
        k.led_brightness = 55;
        CHECK_INT(bala_conf_parse(&k, bad[i]), 1);
        CHECK(!k.leds);
        CHECK_INT(k.led_brightness, 55);
    }
}

static void test_write_too_small(void)
{
    bala_conf_t c = bala_conf_default();
    char buf[16];
    CHECK_INT(bala_conf_write(&c, buf, sizeof(buf)), -ENOSPC);
}

static void test_written_file_has_no_motor_key(void)
{
    bala_conf_t c = bala_conf_default();
    char buf[BALA_CONF_TEXT_MAX];
    CHECK(bala_conf_write(&c, buf, sizeof(buf)) > 0);
    CHECK(strstr(buf, "motors") == NULL && strstr(buf, "enable") == NULL);
}

static void test_save_refused_while_arming_or_running(void)
{
    CHECK(bala_conf_save_allowed(false));
    CHECK(!bala_conf_save_allowed(true));
}

static void test_remote_keys(void)
{
    bala_conf_t c = bala_conf_default();
    CHECK(!c.remote);
    CHECK_INT(c.remote_port, 80);
    CHECK_INT(bala_conf_parse(&c, "remote = 1\nremote_port = 8080\n"), 0);
    CHECK(c.remote);
    CHECK_INT(c.remote_port, 8080);
    CHECK_INT(bala_conf_parse(&c, "remote = 0\nremote_port = 1\n"), 0);
    CHECK(!c.remote);
    CHECK_INT(c.remote_port, 1);
    CHECK_INT(bala_conf_parse(&c, "remote_port = 65535\n"), 0);
    CHECK_INT(c.remote_port, 65535);
}

static void test_remote_out_of_range_keeps_the_default(void)
{
    bala_conf_t c = bala_conf_default(), d = bala_conf_default();
    CHECK_INT(bala_conf_parse(&c, "remote_port = 0\nremote_port = 65536\nremote_port = -1\n"
                                  "remote_port = 80.5\nremote_port = abc\nremote = 2\nremote = on\n"), 7);
    CHECK(same(&c, &d));
    c.remote_port = 8080;
    CHECK_INT(bala_conf_parse(&c, "remote_port = 70000\n"), 1);
    CHECK_INT(c.remote_port, 8080);
}

static void test_remote_round_trip(void)
{
    bala_conf_t c = bala_conf_default();
    c.remote = true;
    c.remote_port = 8080;
    char buf[BALA_CONF_TEXT_MAX];
    CHECK(bala_conf_write(&c, buf, sizeof(buf)) > 0);
    bala_conf_t back = bala_conf_default();
    CHECK_INT(bala_conf_parse(&back, buf), 0);
    CHECK(back.remote);
    CHECK_INT(back.remote_port, 8080);
    CHECK(same(&back, &c));
}

/* AC16: every threshold is a key; one row each: its default, a value in range, one out of range. */
static const struct {
    const char *key;
    size_t      off;
    int         def;
    const char *good;
    int         good_val;
    const char *bad;
} s_keys[] = {
    { "rate", offsetof(bala_conf_t, rate_hz), 100, "120", 120, "49" },
    { "trim", offsetof(bala_conf_t, trim_mdeg), 0, "-1.5", -1500, "10.5" },
    { "v_cmd_max", offsetof(bala_conf_t, v_cmd_mmps), 400, "0.6", 600, "1.1" },
    { "w_cmd_max", offsetof(bala_conf_t, w_cmd_mrads), 2000, "3", 3000, "4.5" },
    { "dz_factor", offsetof(bala_conf_t, dz_factor_milli), BALA_DZ_FACTOR_MILLI, "1.125", 1125, "0.4" },
    { "cmd_timeout", offsetof(bala_conf_t, cmd_timeout_ms), 300, "500", 500, "99" },
    { "remote_port", offsetof(bala_conf_t, remote_port), 80, "8080", 8080, "0" },
    { "led_brightness", offsetof(bala_conf_t, led_brightness), 40, "73", 73, "101" },
    { "arm_lean", offsetof(bala_conf_t, arm_lean_mdeg), 10000, "12.5", 12500, "31" },
    { "arm_rate", offsetof(bala_conf_t, arm_rate_mdps), 10000, "20", 20000, "61" },
    { "arm_time", offsetof(bala_conf_t, arm_time_ms), 1000, "1500", 1500, "199" },
    { "fall_lean", offsetof(bala_conf_t, fall_lean_mdeg), 40000, "45", 45000, "81" },
    { "calib_still", offsetof(bala_conf_t, calib_still_mrads), 30, "0.05", 50, "1.1" },
    { "calib_hand", offsetof(bala_conf_t, calib_hand_mrads), 500, "1.5", 1500, "3.1" },
    { "osc_min", offsetof(bala_conf_t, osc_min_mdeg), 1500, "2", 2000, "0.2" },
    { "osc_step", offsetof(bala_conf_t, osc_step_pct), 70, "100", 100, "101" },
    { "gain", offsetof(bala_conf_t, gain_pct), 100, "150", 150, "29" },
    { "arm_speed", offsetof(bala_conf_t, arm_speed_mmps), 100, "0.25", 250, "1.1" },
    { "osc_growth", offsetof(bala_conf_t, osc_growth_milli), 1300, "1.2", 1200, "2.1" },
    { "osc_swings", offsetof(bala_conf_t, osc_swings), 2, "5", 5, "11" },
    { "osc_half", offsetof(bala_conf_t, osc_half_ms), 500, "0.8", 800, "2.1" },
    { "gain_min", offsetof(bala_conf_t, gain_min_pct), 30, "50", 50, "9" },
    { "ramp", offsetof(bala_conf_t, ramp_ms), 250, "0.5", 500, "0.04" },
    { "hot_time", offsetof(bala_conf_t, hot_ms), 500, "1", 1000, "5.1" },
    { "runaway", offsetof(bala_conf_t, runaway_pct), 90, "80", 80, "49" },
    { "dt_max", offsetof(bala_conf_t, dt_max_milli), 2500, "3.5", 3500, "1.4" },
    { "i2c_fail", offsetof(bala_conf_t, i2c_fail_max), 3, "6", 6, "21" },
    { "trim_step", offsetof(bala_conf_t, trim_step_mdeg), 100, "0.2", 200, "1.5" },
    { "trim_max", offsetof(bala_conf_t, trim_max_mdeg), 10000, "15", 15000, "0.5" },
    { "trim_rate", offsetof(bala_conf_t, trim_rate_mdps), 200, "0.5", 500, "2.5" },
    { "trim_freeze", offsetof(bala_conf_t, trim_freeze_mdeg), 5000, "7", 7000, "31" },
    { "rec_buf_ms", offsetof(bala_conf_t, rec_buf_ms), 1500, "2000", 2000, "199" },
    { "rec_chunk", offsetof(bala_conf_t, rec_chunk), 1024, "512", 512, "255" },
    { "rec_split_kb", offsetof(bala_conf_t, rec_split_kb), 512, "1024", 1024, "63" },
    { "live_kb", offsetof(bala_conf_t, live_kb), 4, "8", 8, "17" },
    { "keepalive_ms", offsetof(bala_conf_t, keepalive_ms), 500, "0", 0, "10001" },
    { "keep_mode", offsetof(bala_conf_t, keep_mode), 3, "1", 1, "4" },
    { "retry_ms", offsetof(bala_conf_t, retry_ms), 1000, "2000", 2000, "199" },
    { "capture_time", offsetof(bala_conf_t, capture_time_ms), 2000, "3000", 3000, "499" },
};
#define N_KEYS (sizeof(s_keys) / sizeof(s_keys[0]))

static int field(const bala_conf_t *c, size_t off)
{
    return *(const int *)((const char *)c + off);
}

static void put_field(bala_conf_t *c, size_t off, int v)
{
    *(int *)((char *)c + off) = v;
}

static void test_every_threshold_key_default_range_and_round_trip(void)
{
    char before[BALA_CONF_TEXT_MAX], after[BALA_CONF_TEXT_MAX], line[96];
    for (size_t i = 0; i < N_KEYS; i++) {
        bala_conf_t d = bala_conf_default();
        CHECK_INT(field(&d, s_keys[i].off), s_keys[i].def);

        bala_conf_t c = bala_conf_default();
        CHECK(bala_conf_write(&c, before, sizeof(before)) > 0);
        snprintf(line, sizeof(line), "%s = %s\n", s_keys[i].key, s_keys[i].bad);
        CHECK_INT(bala_conf_parse(&c, line), 1);
        CHECK_INT(field(&c, s_keys[i].off), s_keys[i].def);
        CHECK(bala_conf_write(&c, after, sizeof(after)) > 0);
        CHECK_STR(before, after);

        snprintf(line, sizeof(line), "%s = %s\n", s_keys[i].key, s_keys[i].good);
        CHECK_INT(bala_conf_parse(&c, line), 0);
        CHECK_INT(field(&c, s_keys[i].off), s_keys[i].good_val);

        bala_conf_t back = bala_conf_default();
        CHECK(bala_conf_write(&c, before, sizeof(before)) > 0);
        CHECK_INT(bala_conf_parse(&back, before), 0);
        CHECK_INT(field(&back, s_keys[i].off), s_keys[i].good_val);
        CHECK(bala_conf_write(&back, after, sizeof(after)) > 0);
        CHECK_STR(before, after);
        CHECK(strstr(before, s_keys[i].key) != NULL);
    }
}

static void test_the_trim_is_bounded_by_trim_max_whatever_the_order(void)
{
    bala_conf_t c = bala_conf_default();
    CHECK_INT(bala_conf_parse(&c, "trim = 12\ntrim_max = 15\n"), 0);
    CHECK_INT(c.trim_mdeg, 12000);
    c = bala_conf_default();
    CHECK_INT(bala_conf_parse(&c, "trim_max = 5\ntrim = 7\n"), 1);
    CHECK_INT(c.trim_mdeg, 0);
    CHECK_INT(c.trim_max_mdeg, 5000);
    CHECK_INT(bala_conf_parse(&c, "trim = -5\n"), 0);
    CHECK_INT(c.trim_mdeg, -5000);
}

static void test_osc_step_100_switches_the_detector_off_and_is_accepted(void)
{
    bala_conf_t c = bala_conf_default();
    CHECK_INT(bala_conf_parse(&c, "osc_step = 100\n"), 0);
    CHECK_INT(c.osc_step_pct, 100);
    CHECK_INT(bala_conf_parse(&c, "osc_step = 49\nosc_step = 101\n"), 2);
    CHECK_INT(c.osc_step_pct, 100);
}

static void test_the_longest_form_of_every_value_fits_the_buffer(void)
{
    bala_conf_t c = bala_conf_default();
    for (size_t i = 0; i < N_KEYS; i++) put_field(&c, s_keys[i].off, -99999);
    c.frame.fwd = -3;
    c.frame.up = -2;
    char buf[BALA_CONF_TEXT_MAX];
    int n = bala_conf_write(&c, buf, sizeof(buf));
    CHECK(n > 0);
    CHECK(n + 256 < (int)sizeof(buf));
}

int main(void)
{
    test_defaults_and_empty();
    test_keys_apply();
    test_unknown_keys_are_ignored();
    test_out_of_range_keeps_the_default();
    test_bad_syntax();
    test_equal_axes_are_refused();
    test_motors_key_has_no_effect();
    test_crlf_and_spacing();
    test_round_trip();
    test_led_keys();
    test_write_too_small();
    test_written_file_has_no_motor_key();
    test_save_refused_while_arming_or_running();
    test_remote_keys();
    test_remote_out_of_range_keeps_the_default();
    test_remote_round_trip();
    test_every_threshold_key_default_range_and_round_trip();
    test_the_trim_is_bounded_by_trim_max_whatever_the_order();
    test_osc_step_100_switches_the_detector_off_and_is_accepted();
    test_the_longest_form_of_every_value_fits_the_buffer();
    return t_report("test_bala_conf");
}
