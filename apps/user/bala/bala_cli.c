#include "bala_cli.h"

#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#define WATCH_MAX_S   600
#define TIMING_MAX    5000
#define WATCH_STEP_MS 100

static void zero_motors(const bala_hw_ops_t *hw)
{
    (void)hw->motors(hw->ctx, 0, 0);
}

static int parse_uint(const char *s, int max)
{
    if (!*s) return -1;
    long v = 0;
    for (; *s; s++) {
        if (*s < '0' || *s > '9') return -1;
        v = v * 10 + (*s - '0');
        if (v > max) return -1;
    }
    return (int)v;
}

static int centi(float v)
{
    return (int)(v * 100.0f + (v >= 0.0f ? 0.5f : -0.5f));
}

static void say(bala_out_fn out, void *octx, const char *fmt, ...)
{
    char line[160];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(line, sizeof(line), fmt, ap);
    va_end(ap);
    out(octx, line);
}

bool bala_cli_is_probe(int argc, char **argv)
{
    return argc >= 2 && !strcmp(argv[1], "probe");
}

static void watch(const bala_hw_ops_t *hw, const bala_frame_t *frame, int seconds, bala_out_fn out,
                  void *octx)
{
    int e0 = 0, e1 = 0, c0 = 0, c1 = 0;
    float heading = 0.0f;
    for (int i = 0; i < seconds * (1000 / WATCH_STEP_MS); i++) {
        float a[3] = { 0 }, g[3] = { 0 };
        bool imu_ok = hw->imu_read(hw->ctx, a, g) == 0;
        if (hw->base_read(hw->ctx, &c0, &c1) == 0) { e0 += c0; e1 += c1; }
        bala_frame_out_t f = { 0 };
        if (imu_ok) bala_frame_imu(frame, a, g, &f);
        heading += f.turn_rate * ((float)WATCH_STEP_MS / 1000.0f);
        say(out, octx, "a=%d,%d,%d g=%d,%d,%d tilt=%d e0=%d e1=%d hdg=%d%s", centi(a[0]), centi(a[1]),
            centi(a[2]), centi(g[0]), centi(g[1]), centi(g[2]), centi(f.lean * 57.29578f), e0, e1,
            centi(heading * 57.29578f), imu_ok ? "" : " imu=err");
        hw->sleep_ms(hw->ctx, WATCH_STEP_MS);
    }
}

static void timing(const bala_hw_ops_t *hw, int n, bala_out_fn out, void *octx)
{
    uint32_t sum = 0, max = 0;
    for (int i = 0; i < n; i++) {
        float a[3], g[3];
        int c0, c1;
        uint32_t t0 = hw->now_us(hw->ctx);
        (void)hw->imu_read(hw->ctx, a, g);
        (void)hw->base_read(hw->ctx, &c0, &c1);
        uint32_t d = hw->now_us(hw->ctx) - t0;
        sum += d;
        if (d > max) max = d;
    }
    say(out, octx, "cycle_us mean=%u max=%u", (unsigned)(n ? sum / (uint32_t)n : 0), (unsigned)max);
}

int bala_cli_probe(const bala_hw_ops_t *hw, const bala_frame_t *frame, int argc, char **argv,
                   bala_out_fn out, void *octx)
{
    int watch_s = 0, timing_n = 0;
    zero_motors(hw);
    for (int i = 2; i < argc; i++) {
        bool is_watch = !strcmp(argv[i], "--watch");
        bool is_timing = !strcmp(argv[i], "--timing");
        int v = (is_watch || is_timing) && i + 1 < argc ? parse_uint(argv[i + 1], is_watch ? WATCH_MAX_S : TIMING_MAX) : -1;
        if (v <= 0) {
            say(out, octx, "usage: bala probe [--watch <seconds>] [--timing <cycles>]");
            zero_motors(hw);
            return 2;
        }
        if (is_watch) watch_s = v; else timing_n = v;
        i++;
    }

    uint8_t who = 0;
    bool imu_ok = hw->imu_who(hw->ctx, &who) == 0;
    int c0, c1;
    bool base_ok = hw->base_read(hw->ctx, &c0, &c1) == 0;
    if (imu_ok) say(out, octx, "imu: who=0x%02x ok", (unsigned)who);
    else say(out, octx, "imu: who=0x%02x missing", (unsigned)who);
    say(out, octx, "base: %s", base_ok ? "ok" : "missing");

    if (imu_ok && watch_s) watch(hw, frame, watch_s, out, octx);
    if (imu_ok && base_ok && timing_n) timing(hw, timing_n, out, octx);

    zero_motors(hw);
    return imu_ok && base_ok ? 0 : 1;
}

int bala_cli_remote_args(int argc, char **argv, bool *remote, int *port, bool *motors_off)
{
    if (argc <= 1) return 1;
    int i = 1;
    bool off = !strcmp(argv[i], "--motors-off");
    if (off && ++i == argc) {
        *motors_off = true;
        return 0;
    }
    if (strcmp(argv[i], "--remote") != 0) return -EINVAL;
    int left = argc - i;
    if (left != 1) {
        int p = left == 3 && strcmp(argv[i + 1], "--port") == 0 ? parse_uint(argv[i + 2], 65535) : 0;
        if (p < 1) return -EINVAL;
        *port = p;
    }
    *remote = true;
    *motors_off = off;
    return 0;
}
