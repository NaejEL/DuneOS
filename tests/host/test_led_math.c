/* LED-01 AC9-AC12: scaling, interpolation, easing, waves and beat generators. */
#include "tassert.h"
#include "duneos/led.h"

#include <math.h>
#include <stdint.h>
#include <stdlib.h>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

static uint32_t s_rng = 12345u;
static uint32_t rnd(void)
{
    s_rng = s_rng * 1664525u + 1013904223u;
    return (s_rng >> 8) ^ (s_rng << 8);
}

/* AC9 */
static void test_scale8_exhaustive(void)
{
    int bad = 0;
    for (unsigned x = 0; x < 256; x++)
        for (unsigned s = 0; s < 256; s++) {
            unsigned want = (x * (s + 1u)) >> 8;
            if (led_scale8((uint8_t)x, (uint8_t)s) != want) bad++;
            unsigned v = led_scale8_video((uint8_t)x, (uint8_t)s);
            if (x == 0 && v != 0) bad++;
            if (x > 0 && s > 0 && (v == 0 || v < want || v > want + 1u)) bad++;
            unsigned a = (x + s > 255u) ? 255u : x + s;
            if (led_qadd8((uint8_t)x, (uint8_t)s) != a) bad++;
            unsigned d = x > s ? x - s : 0;
            if (led_qsub8((uint8_t)x, (uint8_t)s) != d) bad++;
        }
    CHECK_INT(bad, 0);
}

static void test_scale16(void)
{
    int bad = 0;
    for (int i = 0; i < 1000000; i++) {
        uint32_t r = rnd();
        uint16_t x = (uint16_t)r, s = (uint16_t)(rnd());
        if (led_scale16(x, s) != (uint16_t)(((uint64_t)x * ((uint64_t)s + 1)) >> 16)) bad++;
        uint8_t s8 = (uint8_t)(r >> 16);
        if (led_scale16by8(x, s8) != (uint16_t)(((uint64_t)x * ((uint64_t)s8 + 1)) >> 8)) bad++;
    }
    static const uint16_t edges[] = { 0, 1, 255, 256, 32767, 32768, 65534, 65535 };
    for (size_t i = 0; i < 8; i++)
        for (size_t j = 0; j < 8; j++) {
            if (led_scale16(edges[i], edges[j]) != (uint16_t)(((uint64_t)edges[i] * (edges[j] + 1ull)) >> 16)) bad++;
        }
    for (unsigned x = 0; x < 65536; x += 7) {
        if (led_scale16((uint16_t)x, 65535) != x) bad++;
        if (led_scale16by8((uint16_t)x, 255) != x) bad++;
        if (led_scale16((uint16_t)x, 0) != (x >> 16)) bad++;
    }
    CHECK_INT(bad, 0);
}

static void test_map8(void)
{
    int bad = 0;
    for (unsigned lo = 0; lo < 256; lo++)
        for (unsigned hi = 0; hi < 256; hi++) {
            if (led_map8(0, (uint8_t)lo, (uint8_t)hi) != lo) bad++;
            if (led_map8(255, (uint8_t)lo, (uint8_t)hi) != hi) bad++;
            int prev = (int)lo;
            for (unsigned x = 0; x < 256; x++) {
                int v = led_map8((uint8_t)x, (uint8_t)lo, (uint8_t)hi);
                if (hi >= lo ? (v < prev) : (v > prev)) bad++;
                if (v < (int)(lo < hi ? lo : hi) || v > (int)(lo > hi ? lo : hi)) bad++;
                prev = v;
            }
        }
    CHECK_INT(bad, 0);
}

static void test_remap16(void)
{
    CHECK_INT(led_remap16(100, 100, 200, 1000, 2000), 1000);
    CHECK_INT(led_remap16(200, 100, 200, 1000, 2000), 2000);
    CHECK_INT(led_remap16(50, 100, 200, 1000, 2000), 1000);
    CHECK_INT(led_remap16(900, 100, 200, 1000, 2000), 2000);
    CHECK_INT(led_remap16(150, 100, 200, 1000, 2000), 1500);
    CHECK_INT(led_remap16(5, 5, 5, 7, 9), 7);
    CHECK_INT(led_remap16(150, 100, 200, 2000, 1000), 1500);
    int bad = 0;
    for (int i = 0; i < 200000; i++) {
        uint16_t a = (uint16_t)rnd(), b = (uint16_t)rnd(), c = (uint16_t)rnd(), d = (uint16_t)rnd();
        uint16_t v = (uint16_t)rnd();
        if (a == b) continue;
        double lo = a < b ? a : b, hi = a < b ? b : a;
        double vc = v < lo ? lo : (v > hi ? hi : v);
        double want = c + (vc - (double)a) / ((double)b - a) * ((double)d - c);
        if (a > b) want = c + ((double)a - vc) / ((double)a - b) * ((double)d - c);
        if (fabs((double)led_remap16(v, a, b, c, d) - want) > 0.5000001) bad++;
    }
    CHECK_INT(bad, 0);
}

/* AC10 */
static void test_lerp8_exhaustive(void)
{
    int bad = 0;
    for (unsigned a = 0; a < 256; a++)
        for (unsigned b = 0; b < 256; b++) {
            int prev = (int)a;
            if (led_lerp8((uint8_t)a, (uint8_t)b, 0) != a) bad++;
            if (led_lerp8((uint8_t)a, (uint8_t)b, 255) != b) bad++;
            for (unsigned f = 0; f < 256; f++) {
                int v = led_lerp8((uint8_t)a, (uint8_t)b, (uint8_t)f);
                double exact = a + ((double)b - a) * f / 255.0;
                if (fabs(v - exact) > 0.5000001) bad++;
                if (b >= a ? v < prev : v > prev) bad++;
                prev = v;
            }
        }
    CHECK_INT(bad, 0);
}

static void test_lerp16(void)
{
    int bad = 0;
    for (int i = 0; i < 1000000; i++) {
        uint16_t a = (uint16_t)rnd(), b = (uint16_t)rnd(), f = (uint16_t)rnd();
        if (led_lerp16(a, b, 0) != a || led_lerp16(a, b, 65535) != b) bad++;
        double exact = a + ((double)b - a) * f / 65535.0;
        if (fabs((double)led_lerp16(a, b, f) - exact) > 1.0) bad++;
    }
    CHECK_INT(bad, 0);
}

/* AC11 */
static double ref_quad(double t) { return t < 0.5 ? 2 * t * t : 1 - 2 * (1 - t) * (1 - t); }
static double ref_cubic(double t) { return t < 0.5 ? 4 * t * t * t : 1 - pow(-2 * t + 2, 3) / 2; }
static double ref_sine(double t) { return (1 - cos(M_PI * t)) / 2; }

typedef uint8_t (*ease8_fn)(uint8_t);
typedef uint16_t (*ease16_fn)(uint16_t);

static void check_ease8(ease8_fn fn, double (*ref)(double))
{
    int bad = 0;
    CHECK_INT(fn(0), 0);
    CHECK_INT(fn(255), 255);
    int prev = 0;
    for (unsigned x = 0; x < 256; x++) {
        int v = fn((uint8_t)x);
        if (v < prev) bad++;
        if (fabs(v - 255.0 * ref(x / 255.0)) > 1.0) bad++;
        prev = v;
    }
    CHECK_INT(bad, 0);
}

static void check_ease16(ease16_fn fn, double (*ref)(double))
{
    int bad = 0;
    CHECK_INT(fn(0), 0);
    CHECK_INT(fn(65535), 65535);
    int prev = 0;
    for (unsigned x = 0; x < 65536; x++) {
        int v = fn((uint16_t)x);
        if (v < prev) bad++;
        if (fabs(v - 65535.0 * ref(x / 65535.0)) > 4.0) bad++;
        prev = v;
    }
    CHECK_INT(bad, 0);
}

static double ref_smooth(double t) { return t * t * (3 - 2 * t); }

static void test_easing(void)
{
    check_ease8(led_ease8_in_out_quad, ref_quad);
    check_ease8(led_ease8_in_out_cubic, ref_cubic);
    check_ease8(led_ease8_in_out_sine, ref_sine);
    check_ease16(led_ease16_in_out_quad, ref_quad);
    check_ease16(led_ease16_in_out_cubic, ref_cubic);
    check_ease16(led_ease16_in_out_sine, ref_sine);
    check_ease16(led_smoothstep16, ref_smooth);
}

static void test_waves(void)
{
    int bad = 0;
    for (unsigned x = 0; x < 256; x++) {
        if (led_triwave8((uint8_t)x) != (uint8_t)((x < 128 ? x : 255 - x) * 2)) bad++;
        if (led_quadwave8((uint8_t)x) != led_ease8_in_out_quad(led_triwave8((uint8_t)x))) bad++;
        if (led_cubicwave8((uint8_t)x) != led_ease8_in_out_cubic(led_triwave8((uint8_t)x))) bad++;
        double s = 128.0 + 127.5 * sin(2 * M_PI * x / 256.0);
        double c = 128.0 + 127.5 * cos(2 * M_PI * x / 256.0);
        if (fabs(led_sin8((uint8_t)x) - s) > 2.0) bad++;
        if (fabs(led_cos8((uint8_t)x) - c) > 2.0) bad++;
    }
    CHECK_INT(bad, 0);
}

static void test_sin16(void)
{
    double worst = 0;
    int bad = 0;
    for (unsigned t = 0; t < 65536; t++) {
        double e = fabs(led_sin16((uint16_t)t) - 32767.0 * sin(2 * M_PI * t / 65536.0));
        if (e > worst) worst = e;
        if (e > 40.0) bad++;
        double ec = fabs(led_cos16((uint16_t)t) - 32767.0 * cos(2 * M_PI * t / 65536.0));
        if (ec > 40.0) bad++;
    }
    printf("led_sin16 worst error: %.2f / 32767 (%.4f %%)\n", worst, 100.0 * worst / 32767.0);
    CHECK_INT(bad, 0);
}

/* AC12 */
static void within(int got, int want, int tol)
{
    CHECK(abs(got - want) <= tol);
}

static void test_beat16(void)
{
    const uint16_t bpm = 60 << 8;
    within(led_beat16(bpm, 0, 0), 0, 1);
    within(led_beat16(bpm, 250, 0), 16384, 1);
    within(led_beat16(bpm, 500, 0), 32768, 1);
    within(led_beat16(bpm, 750, 0), 49152, 1);
    within((int)led_beat16(bpm, 1000, 0) & 0xFFFF, 0, 1);
    within(led_beat16(bpm, 0, 250), 16384, 1);
    within(led_beat16(bpm, 100, 250), led_beat16(bpm, 350, 0), 0);
    for (uint32_t t = 0; t < 5000; t += 37) CHECK_INT(led_beat8(bpm, t, 11), led_beat16(bpm, t, 11) >> 8);
}

static void check_beatsin(uint16_t bpm, int lo, int hi, uint32_t quarter_ms)
{
    within(led_beatsin16(bpm, (uint16_t)lo, (uint16_t)hi, 0, 0), (lo + hi) / 2, 1);
    within(led_beatsin16(bpm, (uint16_t)lo, (uint16_t)hi, quarter_ms, 0), hi, 1);
    within(led_beatsin16(bpm, (uint16_t)lo, (uint16_t)hi, 3 * quarter_ms, 0), lo, 1);
    int bad = 0;
    for (uint32_t t = 0; t < 10000; t++) {
        int v = led_beatsin16(bpm, (uint16_t)lo, (uint16_t)hi, t, 0);
        if (v < lo || v > hi) bad++;
    }
    CHECK_INT(bad, 0);
}

static void test_beatsin(void)
{
    check_beatsin(60 << 8, 1000, 60000, 250);
    check_beatsin(60 << 8, 0, 65535, 250);
    check_beatsin(120 << 8, 5000, 5100, 125);
    int bad = 0;
    for (uint32_t t = 0; t < 10000; t++) {
        int v = led_beatsin8(60 << 8, 10, 200, t, 0);
        if (v < 10 || v > 200) bad++;
    }
    CHECK_INT(bad, 0);
    within(led_beatsin8(60 << 8, 10, 200, 0, 0), 105, 1);
    within(led_beatsin8(60 << 8, 10, 200, 250, 0), 200, 1);
    within(led_beatsin8(60 << 8, 10, 200, 750, 0), 10, 1);
}

static void test_beat_wrap(void)
{
    /* Documented: now_ms + phase_ms wraps at 2^32. At a beat period that
     * divides 2^32 ms (128 BPM-ish powers of two) the output is continuous. */
    uint16_t bpm = (uint16_t)(60 << 8);
    uint16_t a = led_beat16(bpm, 0xFFFFFFFFu, 0);
    uint16_t b = led_beat16(bpm, 0, 0);
    CHECK(a != b);
}

int main(void)
{
    test_scale8_exhaustive();
    test_scale16();
    test_map8();
    test_remap16();
    test_lerp8_exhaustive();
    test_lerp16();
    test_easing();
    test_waves();
    test_sin16();
    test_beat16();
    test_beatsin();
    test_beat_wrap();
    return t_report("test_led_math");
}
