/* LED-01 AC22 and AC23: the effect contract and every effect's known answer. */
#include "tassert.h"
#include "duneos/led_fx.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#define SENT 0xA5A5u
#define FRAME 160

static led_rgb16_t C0 = { 60000, 30000, 5000 };
static led_rgb16_t C1 = { 0, 0, 0 };

static int eq(led_rgb16_t a, led_rgb16_t b)
{
    return a.r == b.r && a.g == b.g && a.b == b.b;
}

static uint32_t lum(led_rgb16_t c)
{
    return (uint32_t)c.r + c.g + c.b;
}

static led_fx_params_t params(void)
{
    led_fx_params_t p;
    led_fx_params_default(&p);
    p.color[0] = C0;
    p.color[1] = C1;
    return p;
}

typedef struct {
    led_fx_id_t fx;
    led_segment_t seg;
    led_fx_params_t p;
    uint32_t state[256];
    led_rgb16_t frame[FRAME];
} run_t;

static void run_init(run_t *r, led_fx_id_t fx, uint16_t start, uint16_t len, int reverse)
{
    memset(r, 0, sizeof(*r));
    r->fx = fx;
    r->seg.start = start;
    r->seg.len = len;
    r->seg.reverse = (uint8_t)reverse;
    r->p = params();
    for (int i = 0; i < FRAME; i++) r->frame[i] = (led_rgb16_t){ SENT, SENT, SENT };
    led_fx_reset(fx, r->state, len);
}

static void render(run_t *r, uint32_t t)
{
    led_fx_render(r->fx, &r->seg, &r->p, t, r->state, r->frame);
}

static void test_state_sizes(void)
{
    for (int fx = 0; fx < LED_FX_COUNT; fx++) {
        size_t n = led_fx_state_size((led_fx_id_t)fx, 64);
        CHECK(n % 4 == 0);
        CHECK(n <= sizeof(((run_t *)0)->state) / 1);
        CHECK_INT(n != 0, led_fx_is_stateful((led_fx_id_t)fx));
    }
}

static void test_determinism_and_bounds(void)
{
    for (int fx = 0; fx < LED_FX_COUNT; fx++) {
        static const struct { uint16_t start, len; int reverse; } layouts[3] = {
            { 0, 24, 0 }, { 5, 11, 0 }, { 4, 13, 1 },
        };
        for (int l = 0; l < 3; l++) {
            run_t a, b;
            run_init(&a, (led_fx_id_t)fx, layouts[l].start, layouts[l].len, layouts[l].reverse);
            run_init(&b, (led_fx_id_t)fx, layouts[l].start, layouts[l].len, layouts[l].reverse);
            a.p.arg = b.p.arg = (uint16_t)(fx == LED_FX_STATUS ? LED_STATUS_WARN : 40000);
            a.p.intensity = b.p.intensity = 180;
            int bad = 0;
            for (uint32_t t = 0; t < 3000; t += 20) {
                render(&a, t);
                render(&b, t);
                if (memcmp(a.frame, b.frame, sizeof(a.frame)) != 0) bad++;
                for (int i = 0; i < FRAME; i++) {
                    int inside = i >= layouts[l].start && i < layouts[l].start + layouts[l].len;
                    if (!inside && !(a.frame[i].r == SENT && a.frame[i].g == SENT && a.frame[i].b == SENT)) bad++;
                }
            }
            CHECK_INT(bad, 0);
        }
    }
}

static void test_reversed_segment_mirrors(void)
{
    for (int fx = 0; fx < LED_FX_COUNT; fx++) {
        if (fx == LED_FX_GRADIENT) continue;
        run_t fwd, rev;
        run_init(&fwd, (led_fx_id_t)fx, 4, 13, 0);
        run_init(&rev, (led_fx_id_t)fx, 4, 13, 1);
        fwd.p.arg = rev.p.arg = 40000;
        for (uint32_t t = 0; t < 1500; t += 20) {
            render(&fwd, t);
            render(&rev, t);
        }
        int bad = 0;
        for (int i = 0; i < 13; i++) if (!eq(fwd.frame[4 + i], rev.frame[4 + 12 - i])) bad++;
        CHECK_INT(bad, 0);
    }
}

static void test_stateless_replay(void)
{
    for (int fx = 0; fx < LED_FX_COUNT; fx++) {
        if (led_fx_is_stateful((led_fx_id_t)fx)) continue;
        run_t stepped, fresh;
        run_init(&stepped, (led_fx_id_t)fx, 0, 16, 0);
        run_init(&fresh, (led_fx_id_t)fx, 0, 16, 0);
        stepped.p.arg = fresh.p.arg = LED_STATUS_ERROR;
        for (uint32_t t = 0; t <= 1730; t += 10) render(&stepped, t);
        led_fx_render((led_fx_id_t)fx, &fresh.seg, &fresh.p, 1730, NULL, fresh.frame);
        CHECK(memcmp(stepped.frame, fresh.frame, sizeof(stepped.frame)) == 0);
    }
}

static double mean_lum(led_fx_id_t fx, uint32_t frame_ms, uint16_t len)
{
    run_t r;
    run_init(&r, fx, 0, len, 0);
    r.p.intensity = 150;
    r.p.seed = 9;
    r.p.color[1] = (led_rgb16_t){ 0, 0, 0 };
    double sum = 0;
    int n = 0;
    for (uint32_t t = 0; t <= 3000; t += frame_ms) {
        if (fx == LED_FX_LEVEL) r.p.arg = (uint16_t)((t * 37u) & 0xFFFFu);
        render(&r, t);
        if (t >= 1000) {
            for (uint16_t i = 0; i < len; i++) sum += lum(r.frame[i]);
            n++;
        }
    }
    return sum / n / len;
}

static void test_stateful_frame_rate_independence(void)
{
    static const led_fx_id_t fx[] = { LED_FX_TWINKLE, LED_FX_SPARKLE, LED_FX_FIRE, LED_FX_METEOR, LED_FX_LEVEL };
    for (size_t k = 0; k < sizeof(fx) / sizeof(fx[0]); k++) {
        double a = mean_lum(fx[k], 40, 64), b = mean_lum(fx[k], 10, 64);
        double diff = fabs(a - b) / ((a + b) / 2.0);
        printf("fx %d mean luminance 25 fps %.1f vs 100 fps %.1f (%.1f %%)\n", (int)fx[k], a, b, 100.0 * diff);
        CHECK(a > 0 && b > 0);
        CHECK(diff <= 0.15);
    }
}

static void test_periodic(void)
{
    for (int fx = 0; fx < LED_FX_COUNT; fx++) {
        uint32_t slow = led_fx_period_ms((led_fx_id_t)fx, 0), fast = led_fx_period_ms((led_fx_id_t)fx, 255);
        if (slow == 0) {
            CHECK_INT(fast, 0);
            continue;
        }
        CHECK(fast < slow);
        CHECK(led_fx_period_ms((led_fx_id_t)fx, 128) < slow && led_fx_period_ms((led_fx_id_t)fx, 128) > fast);
        if (led_fx_is_stateful((led_fx_id_t)fx)) continue;
        static const uint8_t speeds[3] = { 0, 128, 255 };
        for (int s = 0; s < 3; s++) {
            uint32_t period = led_fx_period_ms((led_fx_id_t)fx, speeds[s]);
            for (uint32_t t0 = 0; t0 < 1300; t0 += 431) {
                run_t a, b;
                run_init(&a, (led_fx_id_t)fx, 0, 16, 0);
                run_init(&b, (led_fx_id_t)fx, 0, 16, 0);
                a.p.speed = b.p.speed = speeds[s];
                render(&a, t0);
                render(&b, t0 + period);
                CHECK(memcmp(a.frame, b.frame, sizeof(a.frame)) == 0);
            }
        }
    }
}

/* ----- known answers ------------------------------------------------------- */

static void test_solid(void)
{
    run_t r;
    run_init(&r, LED_FX_SOLID, 0, 16, 0);
    render(&r, 123);
    for (int i = 0; i < 16; i++) CHECK(eq(r.frame[i], C0));
}

static void test_breathe(void)
{
    run_t r;
    run_init(&r, LED_FX_BREATHE, 0, 4, 0);
    r.p.intensity = 150;
    uint32_t period = led_fx_period_ms(LED_FX_BREATHE, r.p.speed);
    render(&r, 0);
    uint32_t trough = lum(r.frame[0]);
    render(&r, period / 2);
    uint32_t peak = lum(r.frame[0]);
    CHECK(peak > trough);
    CHECK(eq(r.frame[0], C0) || lum(r.frame[0]) + 40 >= lum(C0));
    uint32_t floor16 = 65535u - 150u * 257u;
    int bad = 0;
    for (uint32_t t = 0; t < period; t += 7) {
        render(&r, t);
        if (r.frame[0].r + 1u < led_scale16(C0.r, (uint16_t)floor16)) bad++;
    }
    CHECK_INT(bad, 0);
    r.p.intensity = 0;
    render(&r, 0);
    CHECK(eq(r.frame[0], C0));
}

static void test_blink(void)
{
    static const uint8_t intensities[4] = { 0, 64, 128, 255 };
    for (int k = 0; k < 4; k++) {
        run_t r;
        run_init(&r, LED_FX_BLINK, 0, 3, 0);
        r.p.color[1] = (led_rgb16_t){ 111, 222, 333 };
        r.p.intensity = intensities[k];
        uint32_t period = led_fx_period_ms(LED_FX_BLINK, r.p.speed);
        uint32_t on = 0;
        for (uint32_t t = 0; t < period; t++) {
            render(&r, t);
            if (eq(r.frame[1], C0)) on++;
            else CHECK(eq(r.frame[1], r.p.color[1]));
        }
        long want = (long)period * intensities[k] / 255;
        CHECK(labs((long)on - want) <= 1);
    }
}

static void test_rainbow(void)
{
    run_t r;
    run_init(&r, LED_FX_RAINBOW, 0, 8, 0);
    r.p.intensity = 255;
    uint32_t period = led_fx_period_ms(LED_FX_RAINBOW, r.p.speed);
    render(&r, period / 4);
    for (int i = 1; i < 8; i++) CHECK(eq(r.frame[i], r.frame[0]));
    CHECK(eq(r.frame[0], led_hsv16_to_rgb16(16384, 65535, 65535)));
    led_rgb16_t first = r.frame[0];
    render(&r, period / 2);
    CHECK(!eq(r.frame[0], first));
    CHECK(eq(r.frame[0], led_hsv16_to_rgb16(32768, 65535, 65535)));
}

static void test_rainbow_cycle(void)
{
    run_t r;
    run_init(&r, LED_FX_RAINBOW_CYCLE, 0, 12, 0);
    r.p.intensity = 0;
    uint32_t period = led_fx_period_ms(LED_FX_RAINBOW_CYCLE, r.p.speed);
    render(&r, period / 8);
    uint16_t base = 8192;
    uint16_t delta = (uint16_t)(65536u / 12u);
    for (int i = 0; i < 12; i++)
        CHECK(eq(r.frame[i], led_hsv16_to_rgb16((uint16_t)(base + i * delta), 65535, 65535)));
    led_rgb16_t before[12];
    memcpy(before, r.frame, sizeof(before));
    render(&r, period / 4);
    CHECK(memcmp(before, r.frame, sizeof(before)) != 0);
}

static void test_wipe(void)
{
    for (uint16_t len = 5; len <= 16; len++) {
        run_t r;
        run_init(&r, LED_FX_WIPE, 0, len, 0);
        r.p.color[1] = (led_rgb16_t){ 5, 6, 7 };
        uint32_t period = led_fx_period_ms(LED_FX_WIPE, r.p.speed);
        render(&r, period / 2);
        for (uint16_t i = 0; i < len; i++) CHECK(eq(r.frame[i], i < len / 2 ? C0 : r.p.color[1]));
    }
}

static void test_theater_chase(void)
{
    run_t r;
    run_init(&r, LED_FX_THEATER_CHASE, 0, 14, 0);
    uint32_t period = led_fx_period_ms(LED_FX_THEATER_CHASE, r.p.speed);
    int steps_seen[3] = { 0, 0, 0 };
    for (uint32_t t = 0; t < period; t += period / 30) {
        render(&r, t);
        int matched = -1;
        for (int step = 0; step < 3; step++) {
            int ok = 1;
            for (int i = 0; i < 14; i++)
                if (eq(r.frame[i], C0) != (((i + step) % 3) == 0)) ok = 0;
            if (ok) matched = step;
        }
        CHECK(matched >= 0);
        if (matched >= 0) steps_seen[matched] = 1;
    }
    CHECK(steps_seen[0] && steps_seen[1] && steps_seen[2]);
}

static int brightest(const led_rgb16_t *f, int n)
{
    int best = 0;
    for (int i = 1; i < n; i++) if (lum(f[i]) > lum(f[best])) best = i;
    return best;
}

static void check_trail_monotonic(const led_rgb16_t *f, int n, int head)
{
    for (int i = head + 1; i < n; i++) CHECK(lum(f[i]) <= lum(f[i - 1]));
    for (int i = head - 1; i >= 0; i--) CHECK(lum(f[i]) <= lum(f[i + 1]));
}

static void test_scanner(void)
{
    run_t r;
    const int len = 9;
    run_init(&r, LED_FX_SCANNER, 0, len, 0);
    uint32_t period = led_fx_period_ms(LED_FX_SCANNER, r.p.speed);
    const uint32_t times[3] = { 0, period / 4, period / 2 };
    for (int k = 0; k < 3; k++) {
        render(&r, times[k]);
        int pos = (int)(((uint64_t)(times[k] % period) * 2u * (len - 1)) / period);
        if (pos > len - 1) pos = 2 * (len - 1) - pos;
        CHECK_INT(brightest(r.frame, len), pos);
        CHECK(eq(r.frame[pos], C0));
        check_trail_monotonic(r.frame, len, pos);
    }
    CHECK_INT(brightest((render(&r, 0), r.frame), len), 0);
    render(&r, period / 2);
    CHECK_INT(brightest(r.frame, len), len - 1);
    render(&r, period * 3 / 4);
    CHECK_INT(brightest(r.frame, len), (len - 1) / 2);
}

static void test_comet(void)
{
    run_t r;
    const int len = 16;
    run_init(&r, LED_FX_COMET, 0, len, 0);
    uint32_t period = led_fx_period_ms(LED_FX_COMET, r.p.speed);
    for (uint32_t t = 0; t < period; t += period / 9) {
        render(&r, t);
        int head = (int)(((uint64_t)(t % period) * len) / period);
        CHECK_INT(brightest(r.frame, len), head);
        CHECK(eq(r.frame[head], C0));
        uint32_t prev = lum(r.frame[head]);
        for (int d = 1; d < len; d++) {
            uint32_t v = lum(r.frame[(head - d + len) % len]);
            CHECK(v <= prev);
            prev = v;
        }
    }
}

static double lit_fraction(led_fx_id_t fx, uint8_t intensity, uint16_t len, const led_palette16_t *pal)
{
    run_t r;
    run_init(&r, fx, 0, len, 0);
    r.p.intensity = intensity;
    r.p.palette = pal;
    r.p.seed = 21;
    double lit = 0;
    int n = 0;
    for (uint32_t t = 0; t <= 6000; t += 20) {
        render(&r, t);
        if (t >= 1000) {
            for (uint16_t i = 0; i < len; i++) if (lum(r.frame[i]) != 0) lit++;
            n++;
        }
    }
    return lit / n / len;
}

static void test_twinkle(void)
{
    led_palette16_t uniform;
    for (int k = 0; k < 16; k++) uniform.e[k] = (led_rgb16_t){ 40000, 20000, 10000 };
    run_t r;
    run_init(&r, LED_FX_TWINKLE, 0, 64, 0);
    r.p.palette = &uniform;
    r.p.intensity = 128;
    for (uint32_t t = 0; t <= 3000; t += 20) {
        render(&r, t);
        for (int i = 0; i < 64; i++)
            if (lum(r.frame[i])) {
                CHECK(r.frame[i].r >= r.frame[i].g && r.frame[i].g >= r.frame[i].b);
                CHECK(r.frame[i].r <= 40000);
                CHECK(labs((long)r.frame[i].g * 2 - r.frame[i].r) <= 3);
            }
    }
    static const uint8_t intensity[3] = { 40, 128, 220 };
    for (int k = 0; k < 3; k++) {
        double f = lit_fraction(LED_FX_TWINKLE, intensity[k], 128, &uniform);
        printf("twinkle intensity %u lit fraction %.3f (want %.3f)\n", intensity[k], f, intensity[k] / 255.0);
        CHECK(fabs(f - intensity[k] / 255.0) <= 0.10);
    }
    CHECK(lit_fraction(LED_FX_TWINKLE, 0, 64, NULL) == 0.0);
}

static void test_sparkle(void)
{
    run_t r;
    run_init(&r, LED_FX_SPARKLE, 0, 64, 0);
    r.p.color[1] = (led_rgb16_t){ 700, 800, 900 };
    r.p.intensity = 200;
    for (uint32_t t = 0; t <= 2000; t += 20) {
        render(&r, t);
        for (int i = 0; i < 64; i++) CHECK(eq(r.frame[i], C0) || eq(r.frame[i], r.p.color[1]));
    }
    double prev = -1;
    static const uint8_t intensity[3] = { 60, 160, 255 };
    for (int k = 0; k < 3; k++) {
        double f = lit_fraction(LED_FX_SPARKLE, intensity[k], 128, NULL);
        double want = ceil(128.0 * intensity[k] / 1020.0) / 128.0;
        printf("sparkle intensity %u flash density %.3f (want %.3f)\n", intensity[k], f, want);
        CHECK(fabs(f - want) <= 0.25 * want);
        CHECK(f > prev);
        prev = f;
    }
    CHECK(lit_fraction(LED_FX_SPARKLE, 0, 64, NULL) == 0.0);
}

static void test_fire(void)
{
    static led_rgb16_t heat[256];
    for (int h = 0; h < 256; h++) heat[h] = led_fx_heat_color((uint8_t)h);
    CHECK(heat[0].r == 0 && heat[0].g == 0 && heat[0].b == 0);

    run_t r;
    const int len = 32;
    run_init(&r, LED_FX_FIRE, 0, len, 0);
    r.p.intensity = 200;
    double base = 0, tip = 0;
    int n = 0;
    for (uint32_t t = 0; t <= 4000; t += 20) {
        render(&r, t);
        for (int i = 0; i < len; i++) {
            int found = 0;
            for (int h = 0; h < 256 && !found; h++) found = eq(r.frame[i], heat[h]);
            CHECK(found);
            CHECK(r.frame[i].r >= r.frame[i].g && r.frame[i].g >= r.frame[i].b);
        }
        if (t >= 2000) {
            base += lum(r.frame[0]) + lum(r.frame[1]) + lum(r.frame[2]);
            tip += 3.0 * lum(r.frame[len - 1]);
            n++;
        }
    }
    printf("fire mean luminance of the first 3 pixels %.0f, of the tip x3 %.0f\n", base / n, tip / n);
    CHECK(base > tip);
}

static uint32_t meteor_head(uint32_t len, uint32_t t, uint32_t period)
{
    return (uint32_t)(((uint64_t)(t % period) * len) / period);
}

static void test_meteor(void)
{
    run_t r;
    const int len = 20;
    run_init(&r, LED_FX_METEOR, 0, len, 0);
    r.p.intensity = 200;
    uint32_t period = led_fx_period_ms(LED_FX_METEOR, r.p.speed);
    int trail_seen = 0;
    for (uint32_t t = 0; t <= 2500; t += 20) {
        render(&r, t);
        uint32_t head = meteor_head(len, t, period);
        CHECK(eq(r.frame[head], C0));
        for (int i = 0; i < len; i++) {
            CHECK(lum(r.frame[i]) <= lum(r.frame[head]));
            if ((uint32_t)i != head && lum(r.frame[i]) > 0) trail_seen = 1;
        }
    }
    CHECK(trail_seen);
}

static void test_gradient(void)
{
    for (int space = LED_SPACE_SRGB; space <= LED_SPACE_HSV; space++)
        for (uint8_t nc = 2; nc <= 3; nc++) {
            run_t r;
            run_init(&r, LED_FX_GRADIENT, 0, 14, 0);
            r.p.color[0] = (led_rgb16_t){ 65535, 0, 0 };
            r.p.color[1] = (led_rgb16_t){ 0, 65535, 0 };
            r.p.color[2] = (led_rgb16_t){ 0, 0, 65535 };
            r.p.ncolors = nc;
            r.p.space = (led_space_t)space;
            r.p.arg = 300;
            render(&r, 99);
            led_rgb16_t want[14];
            led_fill_gradient_offset(want, 14, r.p.color, nc, (led_space_t)space, LED_HUE_SHORTEST, 300);
            CHECK(memcmp(want, r.frame, sizeof(want)) == 0);
        }
}

static void test_palette_flow(void)
{
    led_palette16_t pal;
    led_palette16_builtin(&pal, LED_PALETTE_PARTY);
    for (int with_palette = 0; with_palette < 2; with_palette++) {
        run_t a, b;
        run_init(&a, LED_FX_PALETTE_FLOW, 0, 16, 0);
        run_init(&b, LED_FX_PALETTE_FLOW, 0, 16, 0);
        a.p.palette = b.p.palette = with_palette ? &pal : NULL;
        uint32_t period = led_fx_period_ms(LED_FX_PALETTE_FLOW, a.p.speed);
        render(&a, 777);
        render(&b, 777 + period);
        CHECK(memcmp(a.frame, b.frame, sizeof(a.frame)) == 0);
        CHECK(!eq(a.frame[0], a.frame[5]));
        led_rgb16_t before = a.frame[0];
        render(&a, 777 + period / 3);
        CHECK(!eq(before, a.frame[0]));
    }
}

static int is_full_or_dark(led_rgb16_t c, led_rgb16_t full)
{
    return eq(c, full);
}

static void test_level(void)
{
    run_t r;
    run_init(&r, LED_FX_LEVEL, 0, 8, 0);
    r.p.color[1] = (led_rgb16_t){ 0, 0, 40000 };
    r.p.arg = 32768;
    render(&r, 0);
    for (int i = 0; i < 4; i++) CHECK(is_full_or_dark(r.frame[i], C0));
    for (int i = 4; i < 8; i++) CHECK(lum(r.frame[i]) == 0);

    run_init(&r, LED_FX_LEVEL, 0, 8, 0);
    r.p.color[1] = (led_rgb16_t){ 0, 0, 40000 };
    r.p.arg = 36864;
    render(&r, 0);
    for (int i = 0; i < 4; i++) CHECK(eq(r.frame[i], C0));
    double ratio = (double)r.frame[4].r / C0.r;
    CHECK(fabs(ratio - 0.5) <= 0.02);
    for (int i = 5; i < 8; i++) CHECK(lum(r.frame[i]) == 0);

    run_init(&r, LED_FX_LEVEL, 0, 8, 0);
    r.p.color[1] = (led_rgb16_t){ 0, 0, 40000 };
    r.p.arg = 60000;
    render(&r, 0);
    r.p.arg = 10000;
    render(&r, 100);
    CHECK(eq(r.frame[7], r.p.color[1]));
    CHECK(lum(r.frame[1]) > 0 && lum(r.frame[2]) == 0);
    render(&r, 450);
    CHECK(eq(r.frame[7], r.p.color[1]));
    render(&r, 1000);
    CHECK(!eq(r.frame[7], r.p.color[1]));
    CHECK(eq(r.frame[4], r.p.color[1]));
    render(&r, 4000);
    for (int i = 2; i < 8; i++) CHECK(lum(r.frame[i]) == 0);
}

static void test_status(void)
{
    const led_rgb16_t green = led_rgb8_to_rgb16((led_rgb8_t){ 0, 255, 0 });
    const led_rgb16_t amber = led_rgb8_to_rgb16((led_rgb8_t){ 255, 176, 0 });
    const led_rgb16_t red = led_rgb8_to_rgb16((led_rgb8_t){ 255, 0, 0 });
    run_t r;
    run_init(&r, LED_FX_STATUS, 0, 3, 0);

    r.p.arg = LED_STATUS_OK;
    for (uint32_t t = 0; t < 3000; t += 331) { render(&r, t); CHECK(eq(r.frame[0], green) && eq(r.frame[2], green)); }

    r.p.arg = LED_STATUS_OFF;
    render(&r, 10);
    CHECK(lum(r.frame[0]) == 0);

    r.p.arg = LED_STATUS_BUSY;
    render(&r, 0);
    uint32_t trough = lum(r.frame[0]);
    render(&r, 1000);
    uint32_t peak = lum(r.frame[0]);
    CHECK(peak > trough + 20000);
    CHECK(r.frame[0].r == 0 && r.frame[0].g == 0 && r.frame[0].b > 0);

    r.p.arg = LED_STATUS_WARN;
    render(&r, 0);   CHECK(eq(r.frame[0], amber));
    render(&r, 499); CHECK(eq(r.frame[0], amber));
    render(&r, 500); CHECK(lum(r.frame[0]) == 0);
    render(&r, 1000); CHECK(eq(r.frame[0], amber));

    r.p.arg = LED_STATUS_ERROR;
    render(&r, 0);   CHECK(eq(r.frame[0], red));
    render(&r, 250); CHECK(lum(r.frame[0]) == 0);
    render(&r, 500); CHECK(eq(r.frame[0], red));

    r.p.flags = LED_FX_COLOR_OVERRIDE;
    r.p.color[0] = (led_rgb16_t){ 1, 2, 3 };
    r.p.arg = LED_STATUS_OK;
    render(&r, 0);
    CHECK(eq(r.frame[0], r.p.color[0]));
}

static void test_several_segments_one_frame(void)
{
    led_rgb16_t frame[FRAME];
    for (int i = 0; i < FRAME; i++) frame[i] = (led_rgb16_t){ SENT, SENT, SENT };
    led_segment_t a = { 0, 8, 0 }, b = { 8, 8, 1 };
    led_fx_params_t pa = params(), pb = params();
    pb.color[0] = (led_rgb16_t){ 1, 2, 3 };
    led_fx_render(LED_FX_SOLID, &a, &pa, 0, NULL, frame);
    led_fx_render(LED_FX_SOLID, &b, &pb, 0, NULL, frame);
    for (int i = 0; i < 8; i++) CHECK(eq(frame[i], C0));
    for (int i = 8; i < 16; i++) CHECK(eq(frame[i], pb.color[0]));
    for (int i = 16; i < FRAME; i++) CHECK(frame[i].r == SENT);
    led_segment_t none = { 0, 0, 0 };
    led_fx_render(LED_FX_SOLID, &none, &pa, 0, NULL, frame);
    led_fx_render(LED_FX_COUNT, &a, &pa, 0, NULL, frame);
    CHECK(eq(frame[0], C0));
}

int main(void)
{
    test_state_sizes();
    test_determinism_and_bounds();
    test_reversed_segment_mirrors();
    test_stateless_replay();
    test_stateful_frame_rate_independence();
    test_periodic();
    test_solid();
    test_breathe();
    test_blink();
    test_rainbow();
    test_rainbow_cycle();
    test_wipe();
    test_theater_chase();
    test_scanner();
    test_comet();
    test_twinkle();
    test_sparkle();
    test_fire();
    test_meteor();
    test_gradient();
    test_palette_flow();
    test_level();
    test_status();
    test_several_segments_one_frame();
    return t_report("test_led_fx");
}
