#include "bala_conf.h"

#include <errno.h>
#include <stdio.h>
#include <string.h>

bala_conf_t bala_conf_default(void)
{
    bala_conf_t c = {
        .rate_hz = 100,
        .frame = bala_frame_default(),
        .est = BALA_EST_COMP,
        .learn_trim = true,
        .trim_mdeg = 0,
        .v_cmd_mmps = 400,
        .w_cmd_mrads = 2000,
        .dz_factor_milli = BALA_DZ_FACTOR_MILLI,
        .cmd_timeout_ms = 300,
        .leds = true,
        .led_brightness = 40,
    };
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

/* 1: applied, 0: unknown key, -1: known key, bad value. */
static int apply(bala_conf_t *c, const char *key, const char *val)
{
    int m;
    if (!strcmp(key, "rate")) {
        if (!parse_milli(val, &m) || m % 1000 || !in(m / 1000, 50, 200)) return -1;
        c->rate_hz = m / 1000;
    } else if (!strcmp(key, "fwd")) {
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
        if (!parse_milli(val, &m) || (m != 0 && m != 1000)) return -1;
        c->frame.swap = (int8_t)(m / 1000);
    } else if (!strcmp(key, "est")) {
        if (!strcmp(val, "kalman")) c->est = BALA_EST_KALMAN;
        else if (!strcmp(val, "comp")) c->est = BALA_EST_COMP;
        else return -1;
    } else if (!strcmp(key, "learn_trim")) {
        if (!parse_milli(val, &m) || (m != 0 && m != 1000)) return -1;
        c->learn_trim = m != 0;
    } else if (!strcmp(key, "trim")) {
        if (!parse_milli(val, &m) || !in(m, -10000, 10000)) return -1;
        c->trim_mdeg = m;
    } else if (!strcmp(key, "v_cmd_max")) {
        if (!parse_milli(val, &m) || !in(m, 50, 1000)) return -1;
        c->v_cmd_mmps = m;
    } else if (!strcmp(key, "w_cmd_max")) {
        if (!parse_milli(val, &m) || !in(m, 200, 4000)) return -1;
        c->w_cmd_mrads = m;
    } else if (!strcmp(key, "dz_factor")) {
        if (!parse_milli(val, &m) || !in(m, 500, 3000)) return -1;
        c->dz_factor_milli = m;
    } else if (!strcmp(key, "cmd_timeout")) {
        if (!parse_milli(val, &m) || m % 1000 || !in(m / 1000, 100, 2000)) return -1;
        c->cmd_timeout_ms = m / 1000;
    } else if (!strcmp(key, "leds")) {
        if (!parse_milli(val, &m) || (m != 0 && m != 1000)) return -1;
        c->leds = m != 0;
    } else if (!strcmp(key, "led_brightness")) {
        if (!parse_milli(val, &m) || m % 1000 || !in(m / 1000, 1, 100)) return -1;
        c->led_brightness = m / 1000;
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
    char trim[24], vmax[24], wmax[24], dz[24];
    milli(trim, sizeof(trim), c->trim_mdeg);
    milli(vmax, sizeof(vmax), c->v_cmd_mmps);
    milli(wmax, sizeof(wmax), c->w_cmd_mrads);
    milli(dz, sizeof(dz), c->dz_factor_milli);
    int w = snprintf(buf, n,
                     "rate = %d\nfwd = %s\nup = %s\ngyro_sign = %d\nyaw_sign = %d\n"
                     "motor_sign = %d\nswap = %d\nest = %s\nlearn_trim = %d\ntrim = %s\n"
                     "v_cmd_max = %s\nw_cmd_max = %s\ndz_factor = %s\ncmd_timeout = %d\n"
                     "leds = %d\nled_brightness = %d\n",
                     c->rate_hz, bala_frame_axis_name(c->frame.fwd), bala_frame_axis_name(c->frame.up),
                     c->frame.gyro_sign, c->frame.yaw_sign, c->frame.motor_sign, c->frame.swap,
                     c->est == BALA_EST_KALMAN ? "kalman" : "comp", c->learn_trim ? 1 : 0, trim, vmax,
                     wmax, dz, c->cmd_timeout_ms, c->leds ? 1 : 0, c->led_brightness);
    if (w < 0 || (size_t)w >= n) return -ENOSPC;
    return w;
}

bool bala_conf_save_allowed(bool arming_or_running)
{
    return !arming_or_running;
}
