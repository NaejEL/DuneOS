/* LED-01 AC18: blending, saturating maths, fades and blur. */
#include "tassert.h"
#include "duneos/led.h"

#include <math.h>
#include <stdlib.h>

static uint32_t s_seed = 7u;
static uint32_t rnd(void)
{
    s_seed = s_seed * 1664525u + 1013904223u;
    return s_seed >> 8;
}

static led_rgb8_t c8(unsigned r, unsigned g, unsigned b)
{
    led_rgb8_t c = { (uint8_t)r, (uint8_t)g, (uint8_t)b };
    return c;
}

static void test_blend8(void)
{
    int bad = 0;
    for (unsigned a = 0; a < 256; a++)
        for (unsigned b = 0; b < 256; b += 3)
            for (unsigned f = 0; f < 256; f += 5) {
                led_rgb8_t x = led_blend_rgb8(c8(a, b, 255 - a), c8(b, a, a), (uint8_t)f);
                if (x.r != led_lerp8((uint8_t)a, (uint8_t)b, (uint8_t)f)) bad++;
                if (x.g != led_lerp8((uint8_t)b, (uint8_t)a, (uint8_t)f)) bad++;
                if (x.b != led_lerp8((uint8_t)(255 - a), (uint8_t)a, (uint8_t)f)) bad++;
                led_rgb8_t d = c8(a, b, 255 - a);
                led_nblend_rgb8(&d, c8(b, a, a), (uint8_t)f);
                if (d.r != x.r || d.g != x.g || d.b != x.b) bad++;
            }
    CHECK_INT(bad, 0);
    led_rgb8_t e0 = led_blend_rgb8(c8(1, 2, 3), c8(200, 100, 50), 0);
    led_rgb8_t e1 = led_blend_rgb8(c8(1, 2, 3), c8(200, 100, 50), 255);
    CHECK(e0.r == 1 && e0.g == 2 && e0.b == 3);
    CHECK(e1.r == 200 && e1.g == 100 && e1.b == 50);
}

static void test_blend16(void)
{
    int bad = 0;
    for (int i = 0; i < 200000; i++) {
        led_rgb16_t a = { (uint16_t)rnd(), (uint16_t)rnd(), (uint16_t)rnd() };
        led_rgb16_t b = { (uint16_t)rnd(), (uint16_t)rnd(), (uint16_t)rnd() };
        uint16_t f = (uint16_t)rnd();
        led_rgb16_t x = led_blend_rgb16(a, b, f);
        if (x.g != led_lerp16(a.g, b.g, f)) bad++;
        led_rgb16_t d = a;
        led_nblend_rgb16(&d, b, f);
        if (d.r != x.r || d.g != x.g || d.b != x.b) bad++;
    }
    CHECK_INT(bad, 0);
    led_rgb16_t a = { 10, 20, 30 }, b = { 60000, 50000, 40000 };
    led_rgb16_t e0 = led_blend_rgb16(a, b, 0), e1 = led_blend_rgb16(a, b, 65535);
    CHECK(e0.r == 10 && e1.r == 60000 && e1.b == 40000);
    led_rgb16_t ok = led_blend_oklab(a, b, 0);
    CHECK(ok.r == 10 && led_blend_oklab(a, b, 65535).g == 50000);
}

static void test_add_sub_screen_multiply(void)
{
    int bad = 0;
    for (unsigned a = 0; a < 256; a++)
        for (unsigned b = 0; b < 256; b++) {
            led_rgb8_t x = c8(a, b, a), y = c8(b, a, b);
            led_rgb8_t s = led_add_sat_rgb8(x, y);
            if (s.r != (a + b > 255 ? 255 : a + b)) bad++;
            led_rgb8_t d = led_sub_sat_rgb8(x, y);
            if (d.r != (a > b ? a - b : 0) || d.g != (b > a ? b - a : 0)) bad++;
            led_rgb8_t sc = led_screen_rgb8(x, y);
            double want_s = 255.0 - (255.0 - a) * (255.0 - b) / 255.0;
            if (fabs(sc.r - want_s) > 0.5000001 || sc.r != (uint8_t)lround(want_s)) bad++;
            led_rgb8_t mu = led_multiply_rgb8(x, y);
            double want_m = (double)a * b / 255.0;
            if (fabs(mu.r - want_m) > 0.5000001 || mu.r != (uint8_t)lround(want_m)) bad++;
        }
    CHECK_INT(bad, 0);
    CHECK_INT(led_screen_rgb8(c8(0, 0, 0), c8(77, 0, 0)).r, 77);
    CHECK_INT(led_multiply_rgb8(c8(255, 0, 0), c8(77, 0, 0)).r, 77);

    for (int i = 0; i < 100000; i++) {
        led_rgb16_t a = { (uint16_t)rnd(), (uint16_t)rnd(), (uint16_t)rnd() };
        led_rgb16_t b = { (uint16_t)rnd(), (uint16_t)rnd(), (uint16_t)rnd() };
        led_rgb16_t s = led_add_sat_rgb16(a, b), d = led_sub_sat_rgb16(a, b);
        led_rgb16_t sc = led_screen_rgb16(a, b), mu = led_multiply_rgb16(a, b);
        if (s.r != (a.r + b.r > 65535 ? 65535 : a.r + b.r)) bad++;
        if (d.g != (a.g > b.g ? a.g - b.g : 0)) bad++;
        if (fabs(sc.b - (65535.0 - (65535.0 - a.b) * (65535.0 - b.b) / 65535.0)) > 0.5000001) bad++;
        if (fabs(mu.r - (double)a.r * b.r / 65535.0) > 0.5000001) bad++;
    }
    CHECK_INT(bad, 0);
}

static void test_fades(void)
{
    int bad = 0;
    for (unsigned x = 0; x < 256; x++)
        for (unsigned f = 0; f < 256; f++) {
            led_rgb8_t p = c8(x, x, x);
            led_fade_to_black_by_rgb8(&p, 1, (uint8_t)f);
            if (p.r != ((x * (255 - f + 1u)) >> 8)) bad++;
            led_rgb8_t q = c8(x, x, x);
            led_fade_light_by_rgb8(&q, 1, (uint8_t)f);
            if (x > 0 && f < 255 && q.r == 0) bad++;
            if (x == 0 && q.r != 0) bad++;
            if (q.r < p.r) bad++;
        }
    CHECK_INT(bad, 0);
    for (int i = 0; i < 100000; i++) {
        uint16_t x = (uint16_t)rnd();
        uint8_t f = (uint8_t)rnd();
        led_rgb16_t p = { x, x, x }, q = { x, x, x };
        led_fade_to_black_by_rgb16(&p, 1, f);
        led_fade_light_by_rgb16(&q, 1, f);
        if (p.r != led_scale16by8(x, (uint8_t)(255 - f))) bad++;
        if (x > 0 && f < 255 && q.r == 0) bad++;
        if (x == 0 && q.r != 0) bad++;
    }
    CHECK_INT(bad, 0);
    led_rgb8_t arr[5] = { c8(200, 100, 50), c8(1, 1, 1), c8(0, 0, 0), c8(255, 255, 255), c8(9, 9, 9) };
    led_fade_to_black_by_rgb8(arr + 1, 3, 255);
    CHECK(arr[0].r == 200 && arr[1].r == 0 && arr[3].r == 0 && arr[4].r == 9);
}

static void test_blur8(void)
{
    int bad = 0;
    long worst_loss = 0;
    for (int trial = 0; trial < 3000; trial++) {
        led_rgb8_t buf[18];
        size_t n = 1 + (rnd() % 16);
        for (size_t i = 0; i < 18; i++) buf[i] = c8(0x5A, 0x5A, 0x5A);
        for (size_t i = 1; i <= n; i++) buf[i] = c8(rnd(), rnd(), rnd());
        long before = 0;
        for (size_t i = 1; i <= n; i++) before += buf[i].r;
        led_rgb8_t save0 = buf[0], save1 = buf[n + 1];
        uint8_t amount = (uint8_t)rnd();
        led_blur1d_rgb8(buf + 1, n, amount);
        long after = 0;
        for (size_t i = 1; i <= n; i++) after += buf[i].r;
        if (after > before) bad++;
        if (before - after > worst_loss) worst_loss = before - after;
        if (before - after > 2 * 126) bad++;
        if (buf[0].r != save0.r || buf[n + 1].r != save1.r) bad++;
    }
    printf("led_blur1d_rgb8 worst loss per pass per channel: %ld (bound 252)\n", worst_loss);
    CHECK_INT(bad, 0);
    led_rgb8_t same[4] = { c8(10, 20, 30), c8(40, 50, 60), c8(70, 80, 90), c8(5, 5, 5) };
    led_blur1d_rgb8(same, 4, 0);
    CHECK(same[0].r == 10 && same[1].g == 50 && same[2].b == 90);
    led_rgb8_t spike[5] = { c8(0, 0, 0), c8(0, 0, 0), c8(255, 255, 255), c8(0, 0, 0), c8(0, 0, 0) };
    led_blur1d_rgb8(spike, 5, 128);
    CHECK(spike[1].r > 0 && spike[3].r > 0 && spike[2].r < 255);
}

static void test_blur16(void)
{
    int bad = 0;
    for (int trial = 0; trial < 2000; trial++) {
        led_rgb16_t buf[18];
        size_t n = 1 + (rnd() % 16);
        for (size_t i = 0; i < 18; i++) buf[i] = (led_rgb16_t){ 0x5A5A, 0x5A5A, 0x5A5A };
        for (size_t i = 1; i <= n; i++) buf[i] = (led_rgb16_t){ (uint16_t)rnd(), (uint16_t)rnd(), (uint16_t)rnd() };
        long before = 0;
        for (size_t i = 1; i <= n; i++) before += buf[i].g;
        led_blur1d_rgb16(buf + 1, n, (uint8_t)rnd());
        long after = 0;
        for (size_t i = 1; i <= n; i++) after += buf[i].g;
        if (after > before) bad++;
        if (buf[0].g != 0x5A5A || buf[n + 1].g != 0x5A5A) bad++;
    }
    CHECK_INT(bad, 0);
}

int main(void)
{
    test_blend8();
    test_blend16();
    test_add_sub_screen_multiply();
    test_fades();
    test_blur8();
    test_blur16();
    return t_report("test_led_blend");
}
