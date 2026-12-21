#include "bala_conf.h"

#include <errno.h>
#include <stddef.h>
#include <stdint.h>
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
        .remote = false,
        .remote_port = BALA_REMOTE_PORT_DEFAULT,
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

static bool set_flag(const char *val, int8_t *out)
{
    int m;
    if (!parse_milli(val, &m) || (m != 0 && m != 1000)) return false;
    *out = m != 0;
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
    { "trim",        10000, -10000, 0, offsetof(bala_conf_t, trim_mdeg) },
    { "v_cmd_max",   1000,  50,     0, offsetof(bala_conf_t, v_cmd_mmps) },
    { "w_cmd_max",   4000,  200,    0, offsetof(bala_conf_t, w_cmd_mrads) },
    { "dz_factor",   3000,  500,    0, offsetof(bala_conf_t, dz_factor_milli) },
    { "cmd_timeout", 2000,  100,    1, offsetof(bala_conf_t, cmd_timeout_ms) },
    { "remote_port", 65535, 1,      1, offsetof(bala_conf_t, remote_port) },
    { "led_brightness", 100, 1,     1, offsetof(bala_conf_t, led_brightness) },
};

/* The keys that are one byte: an axis, a sign or a 0/1 flag (a bool is one byte). */
enum { K_AXIS, K_SIGN, K_FLAG };
static const struct {
    const char *key;
    uint8_t     kind;
    uint8_t     off;
} s_byte_keys[] = {
    { "fwd",        K_AXIS, offsetof(bala_conf_t, frame.fwd) },
    { "up",         K_AXIS, offsetof(bala_conf_t, frame.up) },
    { "gyro_sign",  K_SIGN, offsetof(bala_conf_t, frame.gyro_sign) },
    { "yaw_sign",   K_SIGN, offsetof(bala_conf_t, frame.yaw_sign) },
    { "motor_sign", K_SIGN, offsetof(bala_conf_t, frame.motor_sign) },
    { "swap",       K_FLAG, offsetof(bala_conf_t, frame.swap) },
    { "learn_trim", K_FLAG, offsetof(bala_conf_t, learn_trim) },
    { "remote",     K_FLAG, offsetof(bala_conf_t, remote) },
    { "leds",       K_FLAG, offsetof(bala_conf_t, leds) },
};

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
    for (size_t i = 0; i < sizeof(s_byte_keys) / sizeof(s_byte_keys[0]); i++) {
        if (strcmp(key, s_byte_keys[i].key) != 0) continue;
        int8_t v;
        uint8_t kind = s_byte_keys[i].kind;
        bool ok = kind == K_AXIS ? bala_frame_parse_axis(val, &v)
                  : kind == K_SIGN ? set_sign(val, &v) : set_flag(val, &v);
        if (!ok) return -1;
        *((int8_t *)c + s_byte_keys[i].off) = v;
        return 1;
    }
    if (strcmp(key, "est") != 0) return 0;
    if (!strcmp(val, "kalman")) c->est = BALA_EST_KALMAN;
    else if (!strcmp(val, "comp")) c->est = BALA_EST_COMP;
    else return -1;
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
                     "remote = %d\nremote_port = %d\nleds = %d\nled_brightness = %d\n",
                     c->rate_hz, bala_frame_axis_name(c->frame.fwd), bala_frame_axis_name(c->frame.up),
                     c->frame.gyro_sign, c->frame.yaw_sign, c->frame.motor_sign, c->frame.swap,
                     c->est == BALA_EST_KALMAN ? "kalman" : "comp", c->learn_trim ? 1 : 0, trim, vmax,
                     wmax, dz, c->cmd_timeout_ms, c->remote ? 1 : 0, c->remote_port,
                     c->leds ? 1 : 0, c->led_brightness);
    if (w < 0 || (size_t)w >= n) return -ENOSPC;
    return w;
}

bool bala_conf_save_allowed(bool arming_or_running)
{
    return !arming_or_running;
}
