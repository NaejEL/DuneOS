/*
 * test_bala_led.c — what the robot's LED bars show (apps/user/bala/bala_led.c, rendered through
 * the real sdk/led into a 10-pixel frame) and the device side that holds the strip
 * (bala_led_dev.c, over a pipe).
 */
#include "bala_led.h"
#include "bala_led_dev.h"
#include "tassert.h"

#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define PX 10

static const bala_led_geom_t G = { 2, { { 0, 5, 0 }, { 5, 5, 1 } } };

static led_palette16_t s_pal;
#define ACCENT_RGB 0x7aa2f7u
static led_rgb16_t ACCENT, FG;

static bala_led_in_t base(void)
{
    bala_led_in_t in;
    memset(&in, 0, sizeof(in));
    in.mode = BALA_IDLE;
    in.battery_percent = 100;
    in.battery_discharging = true;
    in.accent = ACCENT;
    in.accent_back = bala_led_backward(ACCENT_RGB);
    in.fg = FG;
    in.gauge_pal = &s_pal;
    return in;
}

static void render_at(const bala_led_geom_t *g, const bala_led_in_t *in, uint32_t now, led_rgb16_t *frame,
                      bala_led_plan_t *plan_out)
{
    bala_led_plan_t plan;
    bala_led_plan(g, in, &plan);
    uint32_t st[BALA_LED_BARS][BALA_LED_FX_STATE_WORDS];
    memset(st, 0, sizeof(st));
    void *state[BALA_LED_BARS] = { st[0], st[1] };
    bala_led_render(&plan, now, state, frame);
    if (plan_out) *plan_out = plan;
}

static void render(const bala_led_in_t *in, uint32_t now, led_rgb16_t *frame)
{
    memset(frame, 0, PX * sizeof(*frame));
    render_at(&G, in, now, frame, NULL);
}

static double dist(led_rgb16_t a, led_rgb16_t b)
{
    led_oklab_t x = led_rgb16_to_oklab(a), y = led_rgb16_to_oklab(b);
    double dl = (x.l - y.l) / 65536.0, da = (x.a - y.a) / 65536.0, db = (x.b - y.b) / 65536.0;
    return sqrt(dl * dl + da * da + db * db);
}

static bool dark(led_rgb16_t p)
{
    return p.r < 64 && p.g < 64 && p.b < 64;
}

static bool same(led_rgb16_t a, led_rgb16_t b)
{
    return a.r == b.r && a.g == b.g && a.b == b.b;
}

/* Pixel k of the bar b as the effect numbers it: the right bar is reversed in the frame. */
static led_rgb16_t at(const led_rgb16_t *f, unsigned bar, unsigned k)
{
    return bar == 0 ? f[k] : f[9 - k];
}

static unsigned lit(const led_rgb16_t *f, unsigned bar)
{
    unsigned n = 0;
    for (unsigned k = 0; k < 5; k++)
        if (!dark(at(f, bar, k))) n++;
    return n;
}

/* ---- AC5 ------------------------------------------------------------------ */

static bala_led_state_t expect_state(const bala_led_in_t *in)
{
    if (in->force_gauge) return BALA_LED_BALANCE;
    if (in->mode == BALA_FAULT || in->fault != BALA_FAULT_NONE || in->failed || in->gains_failed)
        return BALA_LED_FAULT;
    if (in->mode == BALA_FALLEN) return BALA_LED_FALLEN;
    if (in->wheel_busy) return BALA_LED_WHEEL;
    switch (in->mode) {
    case BALA_CALIB:  return BALA_LED_CALIB;
    case BALA_ARMING: return BALA_LED_ARMING;
    case BALA_RUN:
        return (fabsf(in->ref_speed) >= 0.05f || fabsf(in->ref_turn) >= 0.05f) ? BALA_LED_DRIVE : BALA_LED_BALANCE;
    default:          return in->motors_on ? BALA_LED_READY : BALA_LED_OFF;
    }
}

static void test_every_row_selects_its_effect_and_the_lower_row_wins(void)
{
    static const bala_mode_t modes[] = { BALA_CALIB, BALA_IDLE, BALA_ARMING, BALA_RUN, BALA_FALLEN, BALA_FAULT };
    static const struct { led_fx_id_t fx; } want[BALA_LED_STATE_COUNT] = {
        { LED_FX_STATUS }, { LED_FX_STATUS }, { LED_FX_STATUS }, { LED_FX_BREATHE }, { LED_FX_LEVEL },
        { LED_FX_LEVEL },  { LED_FX_LEVEL },  { LED_FX_BREATHE }, { LED_FX_SOLID },
    };
    unsigned seen[BALA_LED_STATE_COUNT] = { 0 };
    for (unsigned m = 0; m < 6; m++)
    for (unsigned flags = 0; flags < 32; flags++)
    for (unsigned drive = 0; drive < 2; drive++) {
        bala_led_in_t in = base();
        in.mode = modes[m];
        in.failed = flags & 1;
        in.gains_failed = flags & 2;
        in.wheel_busy = flags & 4;
        in.motors_on = flags & 8;
        in.fault = (flags & 16) ? BALA_FAULT_I2C : BALA_FAULT_NONE;
        in.ref_speed = drive ? 0.5f : 0.0f;
        bala_led_plan_t plan;
        bala_led_plan(&G, &in, &plan);
        CHECK_INT(plan.state, expect_state(&in));
        CHECK_INT(plan.body_fx, want[plan.state].fx);
        seen[plan.state]++;
    }
    for (unsigned s = 0; s < BALA_LED_STATE_COUNT; s++) CHECK(seen[s] > 0);

    bala_led_in_t in = base();
    in.mode = BALA_FALLEN; in.wheel_busy = true;
    CHECK_INT(bala_led_classify(&in), BALA_LED_FALLEN);
    in.mode = BALA_CALIB;
    CHECK_INT(bala_led_classify(&in), BALA_LED_WHEEL);
    in.wheel_busy = false; in.failed = true;
    CHECK_INT(bala_led_classify(&in), BALA_LED_FAULT);
    in = base(); in.mode = BALA_RUN; in.fault = BALA_FAULT_RUNAWAY;
    CHECK_INT(bala_led_classify(&in), BALA_LED_FAULT);
}

static void all_ten(const led_rgb16_t *f, bool want_red_amber, bool dark_frame, bool amber)
{
    for (unsigned i = 0; i < PX; i++) {
        if (dark_frame) CHECK(dark(f[i]));
        else if (amber) CHECK(f[i].r > 30000 && f[i].g > 5000 && f[i].g < f[i].r && f[i].b == 0);
        else CHECK(want_red_amber && f[i].r > 60000 && f[i].g == 0 && f[i].b == 0);
    }
}

static void test_fault_is_red_and_blinks_at_two_hertz(void)
{
    led_rgb16_t f[PX];
    for (unsigned cause = 0; cause < 6; cause++) {
        bala_led_in_t in = base();
        in.mode = BALA_RUN;
        switch (cause) {
        case 0: in.mode = BALA_FAULT; break;
        case 1: in.fault = BALA_FAULT_DT; break;
        case 2: in.fault = BALA_FAULT_I2C; break;
        case 3: in.fault = BALA_FAULT_RUNAWAY; break;
        case 4: in.failed = true; break;
        default: in.gains_failed = true; break;
        }
        render(&in, 0, f);
        all_ten(f, true, false, false);
        render(&in, 250, f);
        all_ten(f, false, true, false);
        render(&in, 500, f);
        all_ten(f, true, false, false);
    }
}

static void test_fallen_is_amber_and_blinks_at_one_hertz(void)
{
    led_rgb16_t f[PX];
    bala_led_in_t in = base();
    in.mode = BALA_FALLEN;
    render(&in, 0, f);
    all_ten(f, false, false, true);
    render(&in, 500, f);
    all_ten(f, false, true, false);
}

static led_rgb16_t pal_at(unsigned k)
{
    return led_palette16_get16(&s_pal, (uint16_t)(((uint32_t)k * 65536u) / 5u), 255, LED_PAL_CLAMP);
}

static void test_the_tilt_gauge_fills_from_the_bottom_green_to_red(void)
{
    led_rgb16_t f[PX];
    bala_led_in_t in = base();
    in.mode = BALA_RUN;

    render(&in, 0, f);
    CHECK_INT(lit(f, 0), 0);
    CHECK_INT(lit(f, 1), 0);

    in.lean_deg = 5.0f;
    render(&in, 0, f);
    for (unsigned bar = 0; bar < 2; bar++) {
        CHECK(dist(at(f, bar, 0), pal_at(0)) <= 0.02);
        CHECK(dist(at(f, bar, 1), pal_at(1)) <= 0.02);
        led_rgb16_t third = at(f, bar, 2), full = pal_at(2);
        CHECK(full.g > 0);
        double ratio = (double)third.g / full.g;
        CHECK(ratio > 0.48 && ratio < 0.52);
        CHECK(dark(at(f, bar, 3)));
        CHECK(dark(at(f, bar, 4)));
    }

    in.lean_deg = 12.0f;
    render(&in, 0, f);
    for (unsigned bar = 0; bar < 2; bar++) {
        CHECK(dist(at(f, bar, 0), pal_at(0)) <= 0.02);
        CHECK(dist(at(f, bar, 4), pal_at(4)) <= 0.02);
        led_rgb16_t top = at(f, bar, 4), red = { 65535, 0, 0 };
        CHECK(top.r > 50000 && top.g < 1000 && dist(top, red) < 0.12);
        led_rgb16_t green = at(f, bar, 0);
        CHECK(green.g > 50000 && green.r < 1000);
    }

    in.lean_deg = 5.0f;
    in.trim_deg = 5.0f;
    render(&in, 0, f);
    CHECK_INT(lit(f, 0) + lit(f, 1), 0);
    in.lean_deg = -5.0f;
    in.trim_deg = 0.0f;
    render(&in, 0, f);
    CHECK_INT(lit(f, 0), 3);
}

static double hue_deg(led_rgb16_t c)
{
    led_oklab_t lab = led_rgb16_to_oklab(c);
    return atan2((double)lab.b, (double)lab.a) * 180.0 / 3.14159265358979323846;
}

static void test_driving_shows_each_wheels_share_forward_and_backward(void)
{
    led_rgb16_t f[PX];
    bala_led_in_t in = base();
    in.mode = BALA_RUN;
    in.ref_speed = 0.6f;
    render(&in, 0, f);
    for (unsigned bar = 0; bar < 2; bar++) {
        CHECK_INT(lit(f, bar), 3);
        for (unsigned k = 0; k < 3; k++) CHECK(dist(at(f, bar, k), ACCENT) <= 0.01);
    }

    in.ref_speed = -0.6f;
    render(&in, 0, f);
    for (unsigned bar = 0; bar < 2; bar++) {
        CHECK_INT(lit(f, bar), 3);
        double d = fabs(hue_deg(at(f, bar, 0)) - hue_deg(ACCENT));
        if (d > 180.0) d = 360.0 - d;
        CHECK(fabs(d - 180.0) <= 2.0);
        CHECK(!same(at(f, bar, 0), ACCENT));
    }

    in.accent = bala_led_color(0xfba847u);
    in.accent_back = bala_led_backward(0xfba847u);
    render(&in, 0, f);
    for (unsigned bar = 0; bar < 2; bar++) {
        CHECK_INT(lit(f, bar), 3);
        double d = fabs(hue_deg(at(f, bar, 0)) - hue_deg(in.accent));
        if (d > 180.0) d = 360.0 - d;
        CHECK(fabs(d - 180.0) <= 2.0);
    }
    in.accent = ACCENT;
    in.accent_back = bala_led_backward(ACCENT_RGB);

    in.ref_speed = 0.0f;
    in.ref_turn = 0.4f;
    render(&in, 0, f);
    CHECK_INT(lit(f, 0), 2);
    CHECK_INT(lit(f, 1), 2);
    CHECK(dist(at(f, 0, 0), ACCENT) <= 0.01);
    CHECK(dist(at(f, 1, 0), ACCENT) > 0.05);

    in.ref_turn = 0.04f;
    in.ref_speed = -0.04f;
    CHECK_INT(bala_led_classify(&in), BALA_LED_BALANCE);
    in.ref_turn = 0.0f;
    in.ref_speed = 0.05f;
    CHECK_INT(bala_led_classify(&in), BALA_LED_DRIVE);
}

static void test_backward_colour_is_the_oklch_half_turn_for_every_theme_accent(void)
{
    static const uint32_t accents[] = { 0xfba847, 0x7aa2f7, 0x2a54c0, 0xbd93f9, 0x5a3fc0, 0x88c0d0,
                                        0x2f5f88, 0xc4a7e7, 0x7a4d94, 0xcba6f7, 0x7c2fd4, 0x3b82f6 };
    for (unsigned i = 0; i < sizeof(accents) / sizeof(accents[0]); i++) {
        led_rgb16_t a = bala_led_color(accents[i]), b = bala_led_backward(accents[i]);
        double d = fabs(hue_deg(b) - hue_deg(a));
        if (d > 180.0) d = 360.0 - d;
        CHECK(fabs(d - 180.0) <= 2.0);
        led_oklab_t la = led_rgb16_to_oklab(a), lb = led_rgb16_to_oklab(b);
        CHECK(fabs((la.l - lb.l) / 65536.0) <= 0.01);
    }
}

static void test_arming_fills_with_the_timer(void)
{
    led_rgb16_t f[PX];
    bala_led_in_t in = base();
    in.mode = BALA_ARMING;
    in.arm_frac = 0.5f;
    render(&in, 0, f);
    for (unsigned bar = 0; bar < 2; bar++) {
        CHECK(dist(at(f, bar, 0), ACCENT) <= 0.01);
        CHECK(dist(at(f, bar, 1), ACCENT) <= 0.01);
        double ratio = (double)at(f, bar, 2).b / ACCENT.b;
        CHECK(ratio > 0.48 && ratio < 0.52);
        CHECK(dark(at(f, bar, 3)));
    }
}

static unsigned sum(led_rgb16_t p)
{
    return (unsigned)p.r + p.g + p.b;
}

static void test_idle_is_a_dim_steady_accent_or_a_breath(void)
{
    led_rgb16_t f[PX];
    bala_led_in_t in = base();
    render(&in, 0, f);
    double r = (double)f[0].b / ACCENT.b;
    CHECK(r > 0.09 && r < 0.11);
    for (unsigned i = 1; i < PX; i++) CHECK(same(f[i], f[0]));
    led_rgb16_t again[PX];
    render(&in, 777, again);
    CHECK(!memcmp(f, again, sizeof(f)));

    in.motors_on = true;
    unsigned lo = ~0u, hi = 0;
    for (uint32_t t = 0; t < 4600; t += 200) {
        render(&in, t, f);
        unsigned s = sum(f[0]);
        if (s < lo) lo = s;
        if (s > hi) hi = s;
    }
    CHECK(hi > 2 * lo + 1000);
}

static void test_the_battery_and_remote_markers(void)
{
    led_rgb16_t f[PX], bare[PX];
    bala_led_in_t in = base();
    in.mode = BALA_RUN;
    in.lean_deg = 5.0f;
    render(&in, 0, bare);

    in.battery_valid = true;
    in.battery_percent = 25;
    in.battery_discharging = true;
    render(&in, 0, f);
    for (unsigned bar = 0; bar < 2; bar++) {
        led_rgb16_t top = at(f, bar, 4);
        CHECK(top.r > 30000 && top.g > 5000 && top.g < top.r && top.b == 0);
        for (unsigned k = 0; k < 4; k++) CHECK(same(at(f, bar, k), at(bare, bar, k)));
    }
    render(&in, 500, f);
    for (unsigned bar = 0; bar < 2; bar++) CHECK(dark(at(f, bar, 4)));
    CHECK_INT(bala_led_marker_of(&in), BALA_LED_MARKER_BATTERY);

    in.battery_discharging = false;
    CHECK_INT(bala_led_marker_of(&in), BALA_LED_MARKER_NONE);
    in.battery_discharging = true;
    in.battery_percent = 30;
    CHECK_INT(bala_led_marker_of(&in), BALA_LED_MARKER_NONE);
    in.battery_percent = 5;
    in.battery_valid = false;
    CHECK_INT(bala_led_marker_of(&in), BALA_LED_MARKER_NONE);

    in.battery_valid = true;
    in.remote = BALA_LED_REMOTE_DRIVER;
    CHECK_INT(bala_led_marker_of(&in), BALA_LED_MARKER_BATTERY);
    in.remote = BALA_LED_REMOTE_LOST;
    CHECK_INT(bala_led_marker_of(&in), BALA_LED_MARKER_LOST);
    render(&in, 0, f);
    CHECK(f[4].r > 60000 && f[4].g == 0);
    render(&in, 250, f);
    CHECK(dark(f[4]));
    in.battery_valid = false;
    in.remote = BALA_LED_REMOTE_DRIVER;
    CHECK_INT(bala_led_marker_of(&in), BALA_LED_MARKER_DRIVER);
    render(&in, 123, f);
    CHECK(dist(at(f, 0, 4), ACCENT) <= 0.01);
    in.remote = BALA_LED_REMOTE_LISTENING;
    CHECK_INT(bala_led_marker_of(&in), BALA_LED_MARKER_NONE);

    in.battery_valid = true;
    in.remote = BALA_LED_REMOTE_LOST;
    in.mode = BALA_FAULT;
    CHECK_INT(bala_led_marker_of(&in), BALA_LED_MARKER_NONE);
    in.mode = BALA_FALLEN;
    CHECK_INT(bala_led_marker_of(&in), BALA_LED_MARKER_NONE);
}

/* ---- AC6 ------------------------------------------------------------------ */

static void test_themes_change_the_neutral_states_and_never_the_status_ones(void)
{
    led_rgb16_t a[PX], b[PX];
    bala_led_in_t in = base();
    render(&in, 0, a);
    in.accent = bala_led_color(0xff8800);
    render(&in, 0, b);
    CHECK(memcmp(a, b, sizeof(a)) != 0);

    for (unsigned s = 0; s < 2; s++) {
        in = base();
        in.mode = s ? BALA_FALLEN : BALA_FAULT;
        render(&in, 0, a);
        in.accent = bala_led_color(0xff8800);
        in.fg = bala_led_color(0x101010);
        render(&in, 0, b);
        CHECK(!memcmp(a, b, sizeof(a)));
    }
}

static void test_same_inputs_same_frame_and_nothing_leaves_its_segment(void)
{
    bala_led_geom_t off = { 2, { { 2, 5, 0 }, { 7, 5, 1 } } };
    for (unsigned step = 0; step < 14; step++) {
        bala_led_in_t in = base();
        in.accent = ACCENT;
        in.accent_back = bala_led_backward(ACCENT_RGB);
        switch (step) {
        case 0: in.mode = BALA_FAULT; break;
        case 1: in.mode = BALA_FALLEN; break;
        case 2: in.wheel_busy = true; break;
        case 3: in.mode = BALA_CALIB; break;
        case 4: in.mode = BALA_ARMING; in.arm_frac = 0.7f; break;
        case 5: in.mode = BALA_RUN; in.ref_speed = 0.9f; in.ref_turn = -0.3f; break;
        case 6: in.mode = BALA_RUN; in.lean_deg = 20.0f; break;
        case 7: in.motors_on = true; break;
        case 8: break;
        case 9: in.mode = BALA_RUN; in.battery_valid = true; in.battery_percent = 10; break;
        case 10: in.mode = BALA_RUN; in.remote = BALA_LED_REMOTE_LOST; break;
        case 11: in.mode = BALA_RUN; in.remote = BALA_LED_REMOTE_DRIVER; break;
        case 12: in.mode = BALA_RUN; in.lean_deg = 5.0f; in.ref_turn = 1.0f; in.ref_speed = 1.0f; break;
        default: in.force_gauge = true; in.lean_deg = 3.0f; break;
        }
        led_rgb16_t a[14], b[14];
        for (unsigned i = 0; i < 14; i++) a[i] = b[i] = (led_rgb16_t){ 0x1234, 0x2345, 0x3456 };
        render_at(&off, &in, 300, a, NULL);
        render_at(&off, &in, 300, b, NULL);
        CHECK(!memcmp(a, b, sizeof(a)));
        for (unsigned i = 0; i < 14; i++) {
            if (i >= 2 && i < 12) continue;
            CHECK(same(a[i], ((led_rgb16_t){ 0x1234, 0x2345, 0x3456 })));
        }
    }
}

static void test_the_gauge_can_be_forced_whatever_the_mode(void)
{
    bala_led_in_t in = base();
    in.mode = BALA_FAULT;
    in.force_gauge = true;
    CHECK_INT(bala_led_classify(&in), BALA_LED_BALANCE);
}

static void test_the_unit_has_no_way_to_change_the_motors(void)
{
    const char *files[] = { "../../apps/user/bala/bala_led.h", "../../apps/user/bala/bala_led.c" };
    for (unsigned i = 0; i < 2; i++) {
        FILE *fp = fopen(files[i], "r");
        CHECK(fp != NULL);
        if (!fp) continue;
        char line[256];
        int bad = 0;
        while (fgets(line, sizeof(line), fp))
            if (strstr(line, "enable") || strstr(line, "set_motors") || strstr(line, "bala_run_")) bad++;
        fclose(fp);
        CHECK_INT(bad, 0);
    }
}

/* ---- AC8, AC9: the device side over a pipe ------------------------------------ */

static int g_opens, g_open_rc, g_open_ok_after, g_pipe[2];
static duneos_ledstrip_info_t g_info;

static int fake_open(const char *path, int *fd, duneos_ledstrip_info_t *info)
{
    (void)path;
    g_opens++;
    if (g_open_rc != 0 && g_opens <= g_open_ok_after) return g_open_rc;
    if (g_open_rc == -ENOENT || g_open_rc == -E2BIG) return g_open_rc;
    *fd = g_pipe[1];
    *info = g_info;
    return 0;
}

static void dev_reset(int rc, int ok_after)
{
    g_opens = 0;
    g_open_rc = rc;
    g_open_ok_after = ok_after;
    g_info = (duneos_ledstrip_info_t){ 10, 1, 0, 255, 255, 100, 10 };
    if (g_pipe[0] > 0) { close(g_pipe[0]); }
    CHECK_INT(pipe(g_pipe), 0);
    fcntl(g_pipe[0], F_SETFL, O_NONBLOCK);
}

static long drain(void)
{
    char buf[4096];
    long total = 0, n;
    while ((n = read(g_pipe[0], buf, sizeof(buf))) > 0) total += n;
    return total;
}

static void test_the_strip_is_written_25_times_a_second_in_30_byte_frames(void)
{
    dev_reset(0, 0);
    bala_led_dev_t *d = malloc(sizeof(*d));
    bala_led_dev_init(d, &G, true, 40, fake_open, "/dev/ledstrip0");
    CHECK_INT(bala_led_dev_attach(d, g_pipe[1], &g_info), 0);
    CHECK(d->brightness16 >= 26213 && d->brightness16 <= 26215);
    bala_led_in_t in = base();
    int writes = 0;
    for (uint32_t t = 0; t < 1000; t++) {
        int r = bala_led_dev_tick(d, &in, t);
        CHECK(r == 0 || r == 1);
        if (r == 0) writes++;
        uint32_t w = bala_led_dev_wait_ms(d, t, 100);
        CHECK(w >= 1 && w <= BALA_LED_FRAME_MS);
    }
    CHECK(writes >= 24 && writes <= 26);
    CHECK_INT(drain(), writes * 30L);
    bala_led_dev_close(d);
    CHECK(!bala_led_dev_held(d));
    free(d);
}

static void test_a_busy_node_is_retried_every_two_seconds_and_noted_once(void)
{
    dev_reset(-EBUSY, 2);
    bala_led_dev_t *d = malloc(sizeof(*d));
    bala_led_dev_init(d, &G, true, 40, fake_open, "/dev/ledstrip0");
    bala_led_in_t in = base();
    CHECK_INT(bala_led_dev_tick(d, &in, 0), 1);
    CHECK_INT(g_opens, 1);
    CHECK(bala_led_dev_busy_notice(d));
    CHECK(!bala_led_dev_busy_notice(d));
    uint32_t w = bala_led_dev_wait_ms(d, 100, 100);
    CHECK(w >= 1 && w <= 100);
    for (uint32_t t = 1; t < 2000; t += 100) (void)bala_led_dev_tick(d, &in, t);
    CHECK_INT(g_opens, 1);
    CHECK_INT(bala_led_dev_tick(d, &in, 2000), 1);
    CHECK_INT(g_opens, 2);
    CHECK(!bala_led_dev_busy_notice(d));
    CHECK_INT(bala_led_dev_tick(d, &in, 4000), 0);
    CHECK_INT(g_opens, 3);
    CHECK(bala_led_dev_held(d));
    CHECK_INT(drain(), 30);
    bala_led_dev_close(d);
    free(d);
}

static void test_a_missing_or_too_large_node_is_never_retried(void)
{
    int rcs[2] = { -ENOENT, -E2BIG };
    for (unsigned i = 0; i < 2; i++) {
        dev_reset(rcs[i], 99);
        bala_led_dev_t *d = malloc(sizeof(*d));
        bala_led_dev_init(d, &G, true, 40, fake_open, "/dev/ledstrip0");
        bala_led_in_t in = base();
        for (uint32_t t = 0; t < 20000; t += 50) CHECK_INT(bala_led_dev_tick(d, &in, t), 1);
        CHECK_INT(g_opens, 1);
        CHECK(!bala_led_dev_busy_notice(d));
        CHECK_INT((int)bala_led_dev_wait_ms(d, 5, 100), 100);
        free(d);
    }
}

static void test_leds_off_never_opens(void)
{
    dev_reset(0, 0);
    bala_led_dev_t *d = malloc(sizeof(*d));
    bala_led_dev_init(d, &G, false, 40, fake_open, "/dev/ledstrip0");
    bala_led_in_t in = base();
    for (uint32_t t = 0; t < 3000; t += 10) CHECK_INT(bala_led_dev_tick(d, &in, t), 1);
    CHECK_INT(g_opens, 0);
    bala_led_geom_t none = { 0, { { 0, 0, 0 }, { 0, 0, 0 } } };
    bala_led_dev_init(d, &none, true, 40, fake_open, "/dev/ledstrip0");
    CHECK_INT(bala_led_dev_tick(d, &in, 0), 1);
    CHECK_INT(g_opens, 0);
    free(d);
}

static void test_closing_releases_the_node(void)
{
    dev_reset(0, 0);
    bala_led_dev_t *d = malloc(sizeof(*d));
    bala_led_dev_init(d, &G, true, 40, fake_open, "/dev/ledstrip0");
    bala_led_in_t in = base();
    CHECK_INT(bala_led_dev_tick(d, &in, 0), 0);
    CHECK_INT(g_opens, 1);
    CHECK(bala_led_dev_held(d));
    bala_led_dev_close(d);
    bala_led_dev_close(d);
    CHECK(!bala_led_dev_held(d));
    char buf[64];
    CHECK_INT(read(g_pipe[0], buf, sizeof(buf)), 30);
    CHECK_INT(read(g_pipe[0], buf, sizeof(buf)), 0);
    free(d);
}

static void test_the_brightness_is_a_percent_of_full(void)
{
    CHECK_INT(bala_led_brightness16(100), 65535);
    CHECK(bala_led_brightness16(40) >= 26213 && bala_led_brightness16(40) <= 26215);
    CHECK(bala_led_brightness16(1) >= 654 && bala_led_brightness16(1) <= 656);
    CHECK_INT(bala_led_brightness16(0), bala_led_brightness16(1));
    CHECK_INT(bala_led_brightness16(500), 65535);
}

static void test_the_baked_gauge_palette_is_the_generators_output(void)
{
    static const led_gradient_stop_t stops[] = { { 0, 0, 255, 0 }, { 96, 255, 176, 0 }, { 192, 255, 0, 0 } };
    led_palette16_t want;
    led_palette16_from_stops(&want, stops, 3, LED_SPACE_OKLAB, LED_HUE_SHORTEST);
    CHECK(memcmp(&want, &s_pal, sizeof(want)) == 0);
}

static void test_the_effect_state_of_a_bar_holds_sdk_leds_level_state(void)
{
    bala_led_dev_t *d = NULL;
    (void)d;
    CHECK(sizeof(d->fx_state[0]) >= led_fx_state_size(LED_FX_LEVEL, BALA_LED_PIXELS_MAX));
    CHECK_INT(led_fx_state_size(LED_FX_LEVEL, BALA_LED_PIXELS_MAX), LED_FX_STATE_HDR_BYTES);
    CHECK_INT(led_fx_state_size(LED_FX_SOLID, BALA_LED_PIXELS_MAX), 0);
    CHECK_INT(led_fx_state_size(LED_FX_STATUS, BALA_LED_PIXELS_MAX), 0);
    CHECK_INT(led_fx_state_size(LED_FX_BREATHE, BALA_LED_PIXELS_MAX), 0);
}

int main(void)
{
    bala_led_gauge_palette(&s_pal);
    test_the_effect_state_of_a_bar_holds_sdk_leds_level_state();
    test_the_baked_gauge_palette_is_the_generators_output();
    ACCENT = bala_led_color(ACCENT_RGB);
    FG = bala_led_color(0xe5e7eb);
    test_every_row_selects_its_effect_and_the_lower_row_wins();
    test_fault_is_red_and_blinks_at_two_hertz();
    test_fallen_is_amber_and_blinks_at_one_hertz();
    test_the_tilt_gauge_fills_from_the_bottom_green_to_red();
    test_driving_shows_each_wheels_share_forward_and_backward();
    test_backward_colour_is_the_oklch_half_turn_for_every_theme_accent();
    test_arming_fills_with_the_timer();
    test_idle_is_a_dim_steady_accent_or_a_breath();
    test_the_battery_and_remote_markers();
    test_themes_change_the_neutral_states_and_never_the_status_ones();
    test_same_inputs_same_frame_and_nothing_leaves_its_segment();
    test_the_gauge_can_be_forced_whatever_the_mode();
    test_the_unit_has_no_way_to_change_the_motors();
    test_the_strip_is_written_25_times_a_second_in_30_byte_frames();
    test_a_busy_node_is_retried_every_two_seconds_and_noted_once();
    test_a_missing_or_too_large_node_is_never_retried();
    test_leds_off_never_opens();
    test_closing_releases_the_node();
    test_the_brightness_is_a_percent_of_full();
    return t_report("test_bala_led");
}
