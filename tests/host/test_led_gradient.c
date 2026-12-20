/* LED-01 AC16 and AC17: gradients, hue directions and palettes as data. */
#include "tassert.h"
#include "duneos/led.h"

#include <stdlib.h>
#include <string.h>

#define SENT 0xA5A5

static int eq(led_rgb16_t a, led_rgb16_t b)
{
    return a.r == b.r && a.g == b.g && a.b == b.b;
}

static led_rgb16_t px(unsigned r, unsigned g, unsigned b)
{
    led_rgb16_t c = { (uint16_t)r, (uint16_t)g, (uint16_t)b };
    return c;
}

static void test_ends_and_sentinels(void)
{
    const led_rgb16_t stops[4] = { px(65535, 0, 0), px(0, 65535, 0), px(0, 0, 65535), px(40000, 30000, 1000) };
    for (int sp = LED_SPACE_SRGB; sp <= LED_SPACE_HSV; sp++)
        for (int dir = LED_HUE_SHORTEST; dir <= LED_HUE_BACKWARD; dir++)
            for (uint8_t ns = 2; ns <= 4; ns++)
                for (size_t n = 2; n <= 33; n += 5) {
                    led_rgb16_t buf[40];
                    for (int i = 0; i < 40; i++) buf[i] = px(SENT, SENT, SENT);
                    led_fill_gradient(buf + 3, n, stops, ns, (led_space_t)sp, (led_hue_dir_t)dir);
                    CHECK(eq(buf[3], stops[0]));
                    CHECK(eq(buf[3 + n - 1], stops[ns - 1]));
                    for (int i = 0; i < 3; i++) CHECK(eq(buf[i], px(SENT, SENT, SENT)));
                    for (size_t i = 3 + n; i < 40; i++) CHECK(eq(buf[i], px(SENT, SENT, SENT)));
                }
}

static void test_interior_stops_are_hit(void)
{
    const led_rgb16_t stops[3] = { px(65535, 0, 0), px(0, 65535, 0), px(0, 0, 65535) };
    led_rgb16_t buf[9];
    for (int sp = LED_SPACE_SRGB; sp <= LED_SPACE_HSV; sp++) {
        led_fill_gradient(buf, 9, stops, 3, (led_space_t)sp, LED_HUE_SHORTEST);
        CHECK(eq(buf[4], stops[1]));
    }
}

static uint16_t hue_of(led_rgb16_t c)
{
    return led_rgb16_to_hsv16(c).h;
}

static void hue_walk(led_hue_dir_t dir, int *wraps, int *falls, int *rises)
{
    uint16_t a = 200u * 256u, b = 40u * 256u;
    led_rgb16_t stops[2] = { led_hsv16_to_rgb16_spectrum(a, 65535, 65535),
                             led_hsv16_to_rgb16_spectrum(b, 65535, 65535) };
    led_rgb16_t out[33];
    led_fill_gradient(out, 33, stops, 2, LED_SPACE_HSV, dir);
    *wraps = *falls = *rises = 0;
    for (int i = 1; i < 33; i++) {
        int d = (int)hue_of(out[i]) - (int)hue_of(out[i - 1]);
        if (d < -32768) { (*wraps)++; }
        else if (d > 32768) { (*wraps)++; }
        else if (d < 0) (*falls)++;
        else if (d > 0) (*rises)++;
    }
}

static void test_hue_direction(void)
{
    int wraps, falls, rises;
    hue_walk(LED_HUE_FORWARD, &wraps, &falls, &rises);
    CHECK_INT(wraps, 1);            /* 200 -> 255 -> 0 -> 40 passes through 0 */
    CHECK_INT(falls, 0);
    hue_walk(LED_HUE_BACKWARD, &wraps, &falls, &rises);
    CHECK_INT(wraps, 0);            /* 200 -> 40 straight down */
    CHECK_INT(rises, 0);

    CHECK_INT(led_hue_lerp16(200 * 256, 40 * 256, 0, LED_HUE_SHORTEST), 200 * 256);
    CHECK_INT(led_hue_lerp16(200 * 256, 40 * 256, 65535, LED_HUE_SHORTEST), 40 * 256);
    /* 200 -> 40 is 96 units forward: the shortest arc is the forward one */
    CHECK_INT(led_hue_lerp16(200 * 256, 40 * 256, 32768, LED_HUE_SHORTEST),
              led_hue_lerp16(200 * 256, 40 * 256, 32768, LED_HUE_FORWARD));
    CHECK_INT(led_hue_lerp16(200 * 256, 40 * 256, 32768, LED_HUE_LONGEST),
              led_hue_lerp16(200 * 256, 40 * 256, 32768, LED_HUE_BACKWARD));
    /* 200 -> 100 is 156 units forward: shortest is the backward arc */
    CHECK_INT(led_hue_lerp16(200 * 256, 100 * 256, 32768, LED_HUE_SHORTEST),
              led_hue_lerp16(200 * 256, 100 * 256, 32768, LED_HUE_BACKWARD));
    CHECK_INT(led_hue_lerp16(200 * 256, 100 * 256, 32768, LED_HUE_LONGEST),
              led_hue_lerp16(200 * 256, 100 * 256, 32768, LED_HUE_FORWARD));
    CHECK(led_hue_lerp16(200 * 256, 40 * 256, 32768, LED_HUE_SHORTEST) !=
          led_hue_lerp16(200 * 256, 40 * 256, 32768, LED_HUE_LONGEST));
}

static void test_rainbow_fill(void)
{
    led_rgb16_t buf[20];
    for (int i = 0; i < 20; i++) buf[i] = px(SENT, SENT, SENT);
    led_fill_rainbow(buf + 2, 16, 1000, 777);
    for (int i = 0; i < 16; i++)
        CHECK(eq(buf[2 + i], led_hsv16_to_rgb16((uint16_t)(1000u + (unsigned)i * 777u), 65535, 65535)));
    CHECK(eq(buf[1], px(SENT, SENT, SENT)) && eq(buf[18], px(SENT, SENT, SENT)));
}

static void test_offset_shift_and_wrap(void)
{
    const led_rgb16_t stops[3] = { px(65535, 0, 0), px(0, 65535, 0), px(0, 0, 65535) };
    enum { N = 12 };
    led_rgb16_t base[N], off[N];
    for (int sp = LED_SPACE_SRGB; sp <= LED_SPACE_HSV; sp++) {
        led_fill_gradient(base, N, stops, 3, (led_space_t)sp, LED_HUE_SHORTEST);
        led_fill_gradient_offset(off, N, stops, 3, (led_space_t)sp, LED_HUE_SHORTEST, 256);
        for (int i = 0; i < N; i++) CHECK(eq(off[i], base[(i + 1) % N]));
        led_fill_gradient_offset(off, N, stops, 3, (led_space_t)sp, LED_HUE_SHORTEST, 256u * N);
        for (int i = 0; i < N; i++) CHECK(eq(off[i], base[i]));
    }
    const led_rgb16_t bw[2] = { px(0, 0, 0), px(60000, 60000, 60000) };
    led_rgb16_t a[N], half[N];
    led_fill_gradient(a, N, bw, 2, LED_SPACE_LINEAR, LED_HUE_SHORTEST);
    led_fill_gradient_offset(half, N, bw, 2, LED_SPACE_LINEAR, LED_HUE_SHORTEST, 128);
    for (int i = 0; i + 1 < N; i++) CHECK(half[i].r >= a[i].r && half[i].r <= a[i + 1].r);
}

static void test_degenerate_sizes(void)
{
    const led_rgb16_t stops[2] = { px(1, 2, 3), px(4, 5, 6) };
    led_rgb16_t buf[3] = { px(SENT, 0, 0), px(SENT, 0, 0), px(SENT, 0, 0) };
    led_fill_gradient(buf, 0, stops, 2, LED_SPACE_LINEAR, LED_HUE_SHORTEST);
    CHECK(buf[0].r == SENT);
    led_fill_gradient(buf, 1, stops, 2, LED_SPACE_OKLAB, LED_HUE_SHORTEST);
    CHECK(eq(buf[0], stops[0]) && buf[1].r == SENT);
    led_fill_gradient(buf, 2, stops, 2, LED_SPACE_OKLAB, LED_HUE_SHORTEST);
    CHECK(eq(buf[0], stops[0]) && eq(buf[1], stops[1]) && buf[2].r == SENT);
}

/* AC17 */
static void test_palette_from_stops(void)
{
    static const led_gradient_stop_t stops[] = {
        { 0, 255, 0, 0 }, { 64, 0, 255, 0 }, { 128, 0, 0, 255 }, { 240, 255, 255, 255 },
    };
    CHECK_INT(sizeof(led_gradient_stop_t), 4);
    for (int sp = LED_SPACE_SRGB; sp <= LED_SPACE_HSV; sp++) {
        led_rgb16_t tab[256];
        led_palette256_from_stops(tab, stops, 4, (led_space_t)sp, LED_HUE_SHORTEST);
        for (int k = 0; k < 4; k++) {
            led_rgb8_t c = { stops[k].r, stops[k].g, stops[k].b };
            CHECK(eq(tab[stops[k].pos], led_rgb8_to_rgb16(c)));
        }
        CHECK(eq(tab[255], tab[240]));   /* past the last stop: held */
        led_palette16_t p16;
        led_palette16_from_stops(&p16, stops, 4, (led_space_t)sp, LED_HUE_SHORTEST);
        for (int k = 0; k < 16; k++) CHECK(eq(p16.e[k], tab[k * 16]));
        CHECK(eq(led_palette16_get(&p16, 64, 255, LED_PAL_WRAP), tab[64]));
        CHECK(eq(led_palette16_get(&p16, 128, 255, LED_PAL_CLAMP), tab[128]));
        CHECK(eq(led_palette256_get(tab, 77, 255), tab[77]));
    }
}

static void test_palette_get(void)
{
    led_palette16_t p;
    for (int k = 0; k < 16; k++) p.e[k] = px(1000u * (unsigned)k, 4000u * (unsigned)k, 50u + (unsigned)k);
    for (int k = 0; k < 16; k++) CHECK(eq(led_palette16_get(&p, (uint8_t)(16 * k), 255, LED_PAL_WRAP), p.e[k]));

    led_rgb16_t dim = led_palette16_get(&p, 48, 128, LED_PAL_CLAMP);
    CHECK_INT(dim.g, led_scale16by8(p.e[3].g, 128));

    int bad = 0;
    for (int idx = 240; idx < 256; idx++)
        if (!eq(led_palette16_get(&p, (uint8_t)idx, 255, LED_PAL_CLAMP), p.e[15])) bad++;
    CHECK_INT(bad, 0);
    led_rgb16_t w = led_palette16_get(&p, 255, 255, LED_PAL_WRAP);
    CHECK(w.r < p.e[15].r && w.r > p.e[0].r);
    led_rgb16_t w248 = led_palette16_get(&p, 248, 255, LED_PAL_WRAP);
    CHECK_INT(w248.r, (p.e[15].r + p.e[0].r + 1) / 2);

    led_rgb16_t nb = led_palette16_get(&p, 50, 255, LED_PAL_WRAP | LED_PAL_NOBLEND);
    CHECK(eq(nb, p.e[3]));

    int prev = -1;
    for (unsigned i16 = 3u << 12; i16 <= (4u << 12); i16++) {
        led_rgb16_t c = led_palette16_get16(&p, (uint16_t)(i16 == (4u << 12) ? i16 - 0 : i16), 255, LED_PAL_WRAP);
        if (i16 == (4u << 12)) { CHECK(eq(c, p.e[4])); break; }
        if ((int)c.g < prev) bad++;
        prev = c.g;
    }
    CHECK_INT(bad, 0);
}

static void test_builtin_palettes(void)
{
    for (int id = 0; id < LED_PALETTE_COUNT; id++) {
        const led_gradient_stop_t *s = NULL;
        size_t n = led_palette_builtin_stops((led_palette_id_t)id, &s);
        CHECK(n >= 2 && s != NULL);
        for (size_t i = 1; i < n; i++) CHECK(s[i].pos > s[i - 1].pos);
        led_palette16_t p;
        led_palette16_builtin(&p, (led_palette_id_t)id);
        CHECK(p.e[0].r || p.e[0].g || p.e[0].b || id == LED_PALETTE_HEAT || id == LED_PALETTE_LAVA);
    }
    led_palette16_t heat;
    led_palette16_builtin(&heat, LED_PALETTE_HEAT);
    CHECK(heat.e[0].r == 0 && heat.e[0].g == 0 && heat.e[0].b == 0);
    for (int k = 1; k < 16; k++) CHECK(heat.e[k].r >= heat.e[k - 1].r && heat.e[k].g >= heat.e[k - 1].g);
    CHECK(led_palette_builtin_stops(LED_PALETTE_COUNT, NULL) == 0);
}

int main(void)
{
    test_ends_and_sentinels();
    test_interior_stops_are_hit();
    test_hue_direction();
    test_rainbow_fill();
    test_offset_shift_and_wrap();
    test_degenerate_sizes();
    test_palette_from_stops();
    test_palette_get();
    test_builtin_palettes();
    return t_report("test_led_gradient");
}
