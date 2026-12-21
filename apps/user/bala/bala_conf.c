#include "bala_conf.h"

#include <errno.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

bala_conf_t bala_conf_default(void)
{
    static const bala_conf_t k = {
        .rate_hz = 100,
        .est = BALA_EST_COMP,
        .learn_trim = true,
        .trim_mdeg = 0,
        .v_cmd_mmps = 400,
        .w_cmd_mrads = 2000,
        .dz_factor_milli = BALA_DZ_FACTOR_MILLI,
        .cmd_timeout_ms = 300,
        .remote = false,
        .remote_port = BALA_REMOTE_PORT_DEFAULT,
        .leds = true,
        .led_brightness = 40,
        .arm_lean_mdeg = 10000,
        .arm_rate_mdps = 10000,
        .arm_time_ms = 1000,
        .fall_lean_mdeg = 40000,
        .calib_still_mrads = 30,
        .calib_hand_mrads = 500,
        .osc_min_mdeg = 1500,
        .osc_step_pct = 70,
        .gain_pct = 100,
        .arm_speed_mmps = 100,
        .osc_growth_milli = 1300,
        .osc_swings = 2,
        .osc_half_ms = 500,
        .gain_min_pct = 30,
        .ramp_ms = 250,
        .hot_ms = 500,
        .runaway_pct = 90,
        .dt_max_milli = 2500,
        .i2c_fail_max = 3,
        .trim_step_mdeg = 100,
        .trim_max_mdeg = 10000,
        .trim_rate_mdps = 200,
        .trim_freeze_mdeg = 5000,
        .rec_buf_ms = 1500,
        .rec_chunk = 1024,
        .rec_split_kb = 512,
        .live_kb = 4,
        .keepalive_ms = 500,
        .keep_mode = 3,
        .retry_ms = 1000,
        .capture_time_ms = 2000,
    };
    bala_conf_t c = k;
    c.frame = bala_frame_default();
    return c;
}

/* [-+]digits[.digits] as thousandths; at most three decimals, nothing after. */
static bool parse_milli(const char *s, int *out)
{
    int sign = 1;
    if (*s == '-' || *s == '+') { sign = *s == '-' ? -1 : 1; s++; }
    if (*s < '0' || *s > '9') return false;
    long v = 0;
    while (*s >= '0' && *s <= '9') {
        v = v * 10 + (*s++ - '0');
        if (v > 1000000) return false;
    }
    long frac = 0;
    if (*s == '.') {
        s++;
        int digits = 0;
        while (*s >= '0' && *s <= '9') {
            if (digits == 3) return false;
            frac = frac * 10 + (*s++ - '0');
            digits++;
        }
        if (digits == 0) return false;
        for (; digits < 3; digits++) frac *= 10;
    }
    if (*s != '\0') return false;
    *out = (int)(sign * (v * 1000 + frac));
    return true;
}

static bool in(int v, int lo, int hi)
{
    return v >= lo && v <= hi;
}

static bool set_sign(const char *val, int8_t *out)
{
    int m;
    if (!parse_milli(val, &m) || (m != 1000 && m != -1000)) return false;
    *out = (int8_t)(m / 1000);
    return true;
}

static bool set_axis(const char *val, int8_t *out)
{
    int8_t a;
    if (!bala_frame_parse_axis(val, &a)) return false;
    *out = a;
    return true;
}

/* The keys that are one integer in a range: `whole` ones take no decimals and are stored in
 * units, the others in thousandths. */
static const struct {
    const char *key;
    int         hi;
    int16_t     lo;
    uint8_t     whole;
    uint8_t     off;
} s_int_keys[] = {
    { "rate",        200,   50,     1, offsetof(bala_conf_t, rate_hz) },
    { "trim",        30000, -30000, 0, offsetof(bala_conf_t, trim_mdeg) },
    { "v_cmd_max",   1000,  50,     0, offsetof(bala_conf_t, v_cmd_mmps) },
    { "w_cmd_max",   4000,  200,    0, offsetof(bala_conf_t, w_cmd_mrads) },
    { "dz_factor",   3000,  500,    0, offsetof(bala_conf_t, dz_factor_milli) },
    { "cmd_timeout", 2000,  100,    1, offsetof(bala_conf_t, cmd_timeout_ms) },
    { "remote_port", 65535, 1,      1, offsetof(bala_conf_t, remote_port) },
    { "led_brightness", 100, 1,     1, offsetof(bala_conf_t, led_brightness) },
    { "arm_lean", 30000, 1000, 0, offsetof(bala_conf_t, arm_lean_mdeg) },
    { "arm_rate", 60000, 1000, 0, offsetof(bala_conf_t, arm_rate_mdps) },
    { "arm_time", 5000, 200, 1, offsetof(bala_conf_t, arm_time_ms) },
    { "fall_lean", 80000, 15000, 0, offsetof(bala_conf_t, fall_lean_mdeg) },
    { "calib_still", 1000, 5, 0, offsetof(bala_conf_t, calib_still_mrads) },
    { "calib_hand", 3000, 30, 0, offsetof(bala_conf_t, calib_hand_mrads) },
    { "osc_min", 10000, 300, 0, offsetof(bala_conf_t, osc_min_mdeg) },
    { "osc_step", 100, 50, 1, offsetof(bala_conf_t, osc_step_pct) },
    { "gain", 200, 30, 1, offsetof(bala_conf_t, gain_pct) },
    { "arm_speed", 1000, 10, 0, offsetof(bala_conf_t, arm_speed_mmps) },
    { "osc_growth", 2000, 1010, 0, offsetof(bala_conf_t, osc_growth_milli) },
    { "osc_swings", 10, 1, 1, offsetof(bala_conf_t, osc_swings) },
    { "osc_half", 2000, 100, 0, offsetof(bala_conf_t, osc_half_ms) },
    { "gain_min", 100, 10, 1, offsetof(bala_conf_t, gain_min_pct) },
    { "ramp", 2000, 50, 0, offsetof(bala_conf_t, ramp_ms) },
    { "hot_time", 5000, 100, 0, offsetof(bala_conf_t, hot_ms) },
    { "runaway", 100, 50, 1, offsetof(bala_conf_t, runaway_pct) },
    { "dt_max", 10000, 1500, 0, offsetof(bala_conf_t, dt_max_milli) },
    { "i2c_fail", 20, 1, 1, offsetof(bala_conf_t, i2c_fail_max) },
    { "trim_step", 1000, 10, 0, offsetof(bala_conf_t, trim_step_mdeg) },
    { "trim_max", 30000, 1000, 0, offsetof(bala_conf_t, trim_max_mdeg) },
    { "trim_rate", 2000, 20, 0, offsetof(bala_conf_t, trim_rate_mdps) },
    { "trim_freeze", 30000, 500, 0, offsetof(bala_conf_t, trim_freeze_mdeg) },
    { "rec_buf_ms", 5000, 200, 1, offsetof(bala_conf_t, rec_buf_ms) },
    { "rec_chunk", 2048, 256, 1, offsetof(bala_conf_t, rec_chunk) },
    { "rec_split_kb", 4096, 64, 1, offsetof(bala_conf_t, rec_split_kb) },
    { "live_kb", 16, 0, 1, offsetof(bala_conf_t, live_kb) },
    { "keepalive_ms", 10000, 0, 1, offsetof(bala_conf_t, keepalive_ms) },
    { "keep_mode", 3, 0, 1, offsetof(bala_conf_t, keep_mode) },
    { "retry_ms", 10000, 200, 1, offsetof(bala_conf_t, retry_ms) },
    { "capture_time", 10000, 500, 1, offsetof(bala_conf_t, capture_time_ms) },
};

static bool set_flag(const char *val, bool *out)
{
    int m;
    if (!parse_milli(val, &m) || (m != 0 && m != 1000)) return false;
    *out = m != 0;
    return true;
}

/* 1: applied, 0: unknown key, -1: known key, bad value. */
static int apply(bala_conf_t *c, const char *key, const char *val)
{
    int m;
    for (size_t i = 0; i < sizeof(s_int_keys) / sizeof(s_int_keys[0]); i++) {
        if (strcmp(key, s_int_keys[i].key) != 0) continue;
        if (!parse_milli(val, &m) || (s_int_keys[i].whole && m % 1000)) return -1;
        if (s_int_keys[i].whole) m /= 1000;
        if (!in(m, s_int_keys[i].lo, s_int_keys[i].hi)) return -1;
        *(int *)((char *)c + s_int_keys[i].off) = m;
        return 1;
    }
    bool f;
    if (!strcmp(key, "fwd")) {
        return set_axis(val, &c->frame.fwd) ? 1 : -1;
    } else if (!strcmp(key, "up")) {
        return set_axis(val, &c->frame.up) ? 1 : -1;
    } else if (!strcmp(key, "gyro_sign")) {
        return set_sign(val, &c->frame.gyro_sign) ? 1 : -1;
    } else if (!strcmp(key, "yaw_sign")) {
        return set_sign(val, &c->frame.yaw_sign) ? 1 : -1;
    } else if (!strcmp(key, "motor_sign")) {
        return set_sign(val, &c->frame.motor_sign) ? 1 : -1;
    } else if (!strcmp(key, "swap")) {
        if (!set_flag(val, &f)) return -1;
        c->frame.swap = f;
    } else if (!strcmp(key, "est")) {
        if (!strcmp(val, "kalman")) c->est = BALA_EST_KALMAN;
        else if (!strcmp(val, "comp")) c->est = BALA_EST_COMP;
        else return -1;
    } else if (!strcmp(key, "learn_trim")) {
        return set_flag(val, &c->learn_trim) ? 1 : -1;
    } else if (!strcmp(key, "remote")) {
        return set_flag(val, &c->remote) ? 1 : -1;
    } else if (!strcmp(key, "leds")) {
        return set_flag(val, &c->leds) ? 1 : -1;
    } else {
        return 0;
    }
    return 1;
}

static char *trim_ws(char *s)
{
    while (*s == ' ' || *s == '\t') s++;
    char *e = s + strlen(s);
    while (e > s && (e[-1] == ' ' || e[-1] == '\t' || e[-1] == '\r')) *--e = '\0';
    return s;
}

int bala_conf_parse(bala_conf_t *c, const char *text)
{
    bala_conf_t next = *c;
    int rejected = 0;
    while (*text) {
        char line[96];
        size_t n = 0;
        bool overlong = false;
        while (*text && *text != '\n') {
            if (n < sizeof(line) - 1) line[n++] = *text;
            else overlong = true;
            text++;
        }
        if (*text == '\n') text++;
        line[n] = '\0';
        char *p = trim_ws(line);
        if (*p == '\0' || *p == '#') continue;
        char *eq = strchr(p, '=');
        if (overlong || !eq) { rejected++; continue; }
        *eq = '\0';
        int r = apply(&next, trim_ws(p), trim_ws(eq + 1));
        if (r < 0) rejected++;
    }
    if (!bala_frame_valid(&next.frame)) {
        next.frame = c->frame;
        rejected++;
    }
    if (next.trim_mdeg > next.trim_max_mdeg || next.trim_mdeg < -next.trim_max_mdeg) {
        next.trim_mdeg = c->trim_mdeg;
        rejected++;
    }
    *c = next;
    return rejected;
}

static int milli(char *b, size_t n, int v)
{
    int a = v < 0 ? -v : v;
    return snprintf(b, n, "%s%d.%03d", v < 0 ? "-" : "", a / 1000, a % 1000);
}

int bala_conf_write(const bala_conf_t *c, char *buf, size_t n)
{
    int w = snprintf(buf, n, "fwd = %s\nup = %s\ngyro_sign = %d\nyaw_sign = %d\nmotor_sign = %d\n"
                     "swap = %d\nest = %s\nlearn_trim = %d\nremote = %d\nleds = %d\n",
                     bala_frame_axis_name(c->frame.fwd), bala_frame_axis_name(c->frame.up),
                     c->frame.gyro_sign, c->frame.yaw_sign, c->frame.motor_sign, c->frame.swap,
                     c->est == BALA_EST_KALMAN ? "kalman" : "comp", c->learn_trim ? 1 : 0,
                     c->remote ? 1 : 0, c->leds ? 1 : 0);
    if (w < 0 || (size_t)w >= n) return -ENOSPC;
    for (size_t i = 0; i < sizeof(s_int_keys) / sizeof(s_int_keys[0]); i++) {
        int v = *(const int *)((const char *)c + s_int_keys[i].off);
        char num[24];
        if (s_int_keys[i].whole) snprintf(num, sizeof(num), "%d", v);
        else milli(num, sizeof(num), v);
        int k = snprintf(buf + w, n - (size_t)w, "%s = %s\n", s_int_keys[i].key, num);
        if (k < 0 || (size_t)k >= n - (size_t)w) return -ENOSPC;
        w += k;
    }
    return w;
}

bool bala_conf_save_allowed(bool arming_or_running)
{
    return !arming_or_running;
}
