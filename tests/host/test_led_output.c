/* LED-01 AC20 and AC21: output stage, dither, 16-bit fades, power estimate, 2-D mapping. */
#include "tassert.h"
#include "duneos/led.h"
#include "duneos/ledstrip_core.h"

#include <stdlib.h>
#include <string.h>

static void test_exact_mean(void)
{
    static const uint32_t pixels[3] = { 0, 1, 7 };
    static const uint32_t starts[3] = { 0, 77, 100003 };
    long bad = 0;
    for (uint32_t v = 0; v <= 65280; v++) {
        long want = (long)(v >> 8) * 256 + (v & 255);
        for (int p = 0; p < 3; p++)
            for (uint32_t ch = 0; ch < 3; ch++)
                for (int w = 0; w < 3; w++) {
                    long sum = 0;
                    for (uint32_t f = 0; f < 256; f++) sum += led_dither8((uint16_t)v, pixels[p], ch, starts[w] + f);
                    if (sum != want) bad++;
                }
    }
    CHECK_INT(bad, 0);
}

static int longest_run(uint16_t v, uint32_t pixel)
{
    int best = 1, run = 1;
    uint8_t first = led_dither8(v, pixel, 0, 0), prev = first;
    for (uint32_t f = 1; f < 512; f++) {
        uint8_t o = led_dither8(v, pixel, 0, f);
        if (o == prev) { run++; if (run > best) best = run; }
        else run = 1;
        prev = o;
    }
    return best;
}

static void test_bit_reversed_runs(void)
{
    int worst_mid = 0, bad_bound = 0;
    for (unsigned frac = 1; frac < 256; frac++) {
        int r = longest_run((uint16_t)(0x1200u | frac), 0);
        unsigned minority = frac < 128 ? frac : 256 - frac;
        if (frac >= 32 && frac <= 224 && r > worst_mid) worst_mid = r;
        /* the less frequent output is spread evenly: the other one never waits long */
        if (r > (int)(512u / minority) + 2) bad_bound++;
    }
    printf("dither longest run of identical outputs: %d frames for a fraction in 32..224; "
           "in general at most 512 / min(f, 256 - f) + 2\n", worst_mid);
    CHECK(worst_mid <= 8);
    CHECK_INT(bad_bound, 0);
    CHECK_INT(longest_run(0x1200, 0), 512);   /* no fraction: the same byte throughout */
}

static void test_output_matches_stages(void)
{
    led_rgb16_t in[3] = { { 65535, 40000, 1234 }, { 0, 65280, 255 }, { 30000, 30001, 30002 } };
    uint8_t out[9];
    for (uint32_t frame = 0; frame < 300; frame += 7) {
        led_output(in, out, 3, 40000, frame);
        for (int i = 0; i < 3; i++) {
            CHECK_INT(out[3 * i], led_dither8(led_apply_brightness16(in[i].r, 40000), (uint32_t)i, 0, frame));
            CHECK_INT(out[3 * i + 1], led_dither8(led_apply_brightness16(in[i].g, 40000), (uint32_t)i, 1, frame));
            CHECK_INT(out[3 * i + 2], led_dither8(led_apply_brightness16(in[i].b, 40000), (uint32_t)i, 2, frame));
        }
    }
    led_output(in, out, 3, 65535, 5);
    CHECK_INT(out[0], 255);
    led_output(in, out, 3, 0, 5);
    for (int i = 0; i < 9; i++) CHECK_INT(out[i], 0);
    CHECK_INT(led_apply_brightness16(12345, 65535), 12345);
    CHECK_INT(led_apply_brightness16(65535, 0), 0);

    uint8_t nd[9];
    led_output_nodither(in, nd, 3, 65535);
    CHECK_INT(nd[0], 255);
    CHECK_INT(nd[3 + 1], 255);
    CHECK_INT(nd[5], 1);
}

static void test_output_writes_exactly_n(void)
{
    uint8_t buf[3 * 6 + 8];
    memset(buf, 0xEE, sizeof(buf));
    led_rgb16_t in[6];
    for (int i = 0; i < 6; i++) in[i] = (led_rgb16_t){ 50000, 20000, 100 };
    led_output(in, buf + 4, 6, 65535, 3);
    for (int i = 0; i < 4; i++) CHECK_INT(buf[i], 0xEE);
    for (int i = 4 + 18; i < (int)sizeof(buf); i++) CHECK_INT(buf[i], 0xEE);
}

static int longest_equal_run(const int *v, int n)
{
    int best = 1, run = 1;
    for (int i = 1; i < n; i++) {
        if (v[i] == v[i - 1]) { run++; if (run > best) best = run; }
        else run = 1;
    }
    return best;
}

static void test_sixteen_bit_fade(void)
{
    enum { FRAMES = 1000 };
    int pre16[FRAMES], chain8[FRAMES];
    uint16_t brightness16 = 10u * 257u;
    for (int k = 0; k < FRAMES; k++) {
        uint32_t level16 = 65535u - (uint32_t)((uint64_t)65535u * (uint64_t)k / FRAMES);
        pre16[k] = led_apply_brightness16((uint16_t)level16, brightness16);
        uint8_t level8 = (uint8_t)(255u - (uint32_t)(255u * (uint64_t)k / FRAMES));
        chain8[k] = led_scale8(led_scale8(level8, 255), 10);
    }
    int run16 = longest_equal_run(pre16, FRAMES);
    int run8 = longest_equal_run(chain8, FRAMES);
    printf("10 s fade at brightness 10/255, 100 fps: 16-bit pre-dither longest run %d frames, "
           "8-bit scale8 chain longest run %d frames\n", run16, run8);
    CHECK(run16 <= 2);
    CHECK(run8 >= 50);
}

static void test_power_matches_kernel(void)
{
    uint8_t rgb[3 * 9];
    for (int i = 0; i < 27; i++) rgb[i] = (uint8_t)(i * 9);
    CHECK_INT(led_power_estimate_ma(rgb, 9), ledstrip_estimate_ma(rgb, 9));
    memset(rgb, 255, sizeof(rgb));
    CHECK_INT(led_power_estimate_ma(rgb, 8), 344);
}

/* AC21 */
static void test_xy(void)
{
    for (unsigned w = 1; w <= 16; w++)
        for (unsigned h = 1; h <= 16; h++)
            for (unsigned flags = 0; flags < 4; flags++) {
                int seen[256] = { 0 };
                int bad = 0;
                for (unsigned y = 0; y < h; y++)
                    for (unsigned x = 0; x < w; x++) {
                        unsigned i = led_xy((uint8_t)x, (uint8_t)y, (uint8_t)w, (uint8_t)h, (uint8_t)flags);
                        if (i >= w * h || seen[i]++) bad++;
                        if (flags == 0 && i != y * w + x) bad++;
                        if (flags == LED_XY_SERPENTINE && i != y * w + ((y & 1u) ? w - 1 - x : x)) bad++;
                        if (flags == LED_XY_TRANSPOSE && i != x * h + y) bad++;
                        if (flags == (LED_XY_TRANSPOSE | LED_XY_SERPENTINE) && i != x * h + ((x & 1u) ? h - 1 - y : y)) bad++;
                    }
                for (unsigned i = 0; i < w * h; i++) if (seen[i] != 1) bad++;
                CHECK_INT(bad, 0);
                CHECK_INT(led_xy((uint8_t)w, 0, (uint8_t)w, (uint8_t)h, (uint8_t)flags), LED_XY_INVALID);
                CHECK_INT(led_xy(0, (uint8_t)h, (uint8_t)w, (uint8_t)h, (uint8_t)flags), LED_XY_INVALID);
            }
    CHECK_INT(led_xy(254, 254, 255, 255, 0), 255 * 255 - 1);
}

int main(void)
{
    test_exact_mean();
    test_bit_reversed_runs();
    test_output_matches_stages();
    test_output_writes_exactly_n();
    test_sixteen_bit_fade();
    test_power_matches_kernel();
    test_xy();
    return t_report("test_led_output");
}
