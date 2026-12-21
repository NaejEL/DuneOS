/*
 * test_bala_conf.c — the bala.conf parser and writer (apps/user/bala/bala_conf.c).
 */
#include "bala_conf.h"
#include "tassert.h"

#include <errno.h>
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
    char buf[512];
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
    char buf[512];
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
    char buf[512];
    CHECK(bala_conf_write(&c, buf, sizeof(buf)) > 0);
    bala_conf_t back = bala_conf_default();
    CHECK_INT(bala_conf_parse(&back, buf), 0);
    CHECK(back.remote);
    CHECK_INT(back.remote_port, 8080);
    CHECK(same(&back, &c));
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
    return t_report("test_bala_conf");
}
