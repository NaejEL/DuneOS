/* LED-01 AC13-AC15: HSV, linear light, OKLab. */
#include "tassert.h"
#include "duneos/led.h"

#include <math.h>
#include <stdlib.h>

static void test_rainbow(void)
{
    led_rgb8_t c = led_hsv8_to_rgb8_rainbow(0, 255, 255);
    CHECK(c.r == 255 && c.g == 0 && c.b == 0);
    c = led_hsv8_to_rgb8_rainbow(96, 255, 255);
    CHECK(c.r == 0 && c.g == 255 && c.b == 0);
    c = led_hsv8_to_rgb8_rainbow(160, 255, 255);
    CHECK(c.r == 0 && c.g == 0 && c.b == 255);
    c = led_hsv8_to_rgb8_rainbow(64, 255, 255);
    CHECK(abs(c.r - c.g) <= 2 && c.b == 0);

    int bad = 0;
    for (unsigned h = 0; h < 256; h++)
        for (unsigned v = 0; v < 256; v += 5) {
            led_rgb8_t g = led_hsv8_to_rgb8_rainbow((uint8_t)h, 0, (uint8_t)v);
            if (g.r != g.g || g.g != g.b) bad++;
        }
    CHECK_INT(bad, 0);
}

static void test_spectrum(void)
{
    led_rgb8_t c = led_hsv8_to_rgb8_spectrum(0, 255, 255);
    CHECK(abs(c.r - 255) <= 1 && c.g <= 1 && c.b <= 1);
    c = led_hsv8_to_rgb8_spectrum(85, 255, 255);
    CHECK(c.r <= 1 && abs(c.g - 255) <= 1 && c.b <= 1);
    c = led_hsv8_to_rgb8_spectrum(170, 255, 255);
    CHECK(c.r <= 1 && c.g <= 1 && abs(c.b - 255) <= 1);
}

static void test_hsv_round_trip(void)
{
    int worst = 0;
    for (unsigned h = 0; h < 256; h++) {
        led_rgb8_t a = led_hsv8_to_rgb8_spectrum((uint8_t)h, 255, 255);
        led_hsv8_t hsv = led_rgb8_to_hsv8(a);
        led_rgb8_t b = led_hsv8_to_rgb8_spectrum(hsv.h, hsv.s, hsv.v);
        int d = abs(a.r - b.r);
        if (abs(a.g - b.g) > d) d = abs(a.g - b.g);
        if (abs(a.b - b.b) > d) d = abs(a.b - b.b);
        if (d > worst) worst = d;
    }
    printf("led_rgb8_to_hsv8 round trip worst channel error: %d\n", worst);
    CHECK(worst <= 3);
    led_hsv8_t grey = led_rgb8_to_hsv8((led_rgb8_t){ 90, 90, 90 });
    CHECK(grey.s == 0 && grey.v == 90);
}

static void test_hsv16(void)
{
    int worst_step = 0;
    led_rgb16_t prev = led_hsv16_to_rgb16(65535, 65535, 65535);
    for (unsigned h = 0; h < 65536; h++) {
        led_rgb16_t c = led_hsv16_to_rgb16((uint16_t)h, 65535, 65535);
        int d = abs((int)c.r - prev.r);
        if (abs((int)c.g - prev.g) > d) d = abs((int)c.g - prev.g);
        if (abs((int)c.b - prev.b) > d) d = abs((int)c.b - prev.b);
        if (d > worst_step) worst_step = d;
        prev = c;
    }
    printf("led_hsv16_to_rgb16 worst per-hue-step channel change: %d / 65535\n", worst_step);
    CHECK(worst_step <= 8);

    int bad = 0;
    for (unsigned h = 0; h < 256; h++) {
        led_rgb16_t c = led_hsv16_to_rgb16((uint16_t)(h << 8), 65535, 65535);
        led_rgb8_t r = led_hsv8_to_rgb8_rainbow((uint8_t)h, 255, 255);
        if (abs((c.r >> 8) - r.r) > 1 || abs((c.g >> 8) - r.g) > 1 || abs((c.b >> 8) - r.b) > 1) bad++;
    }
    CHECK_INT(bad, 0);
    led_rgb16_t grey = led_hsv16_to_rgb16(12345, 0, 40000);
    CHECK(grey.r == grey.g && grey.g == grey.b);
    led_rgb16_t sp = led_hsv16_to_rgb16_spectrum(0, 65535, 65535);
    CHECK(sp.r == 65535 && sp.g == 0 && sp.b == 0);
    led_hsv16_t hv = led_rgb16_to_hsv16(led_hsv16_to_rgb16_spectrum(30000, 65535, 65535));
    CHECK(abs((int)hv.h - 30000) <= 4 && hv.s == 65535 && hv.v == 65535);
}

/* AC14 */
static void test_linear_light(void)
{
    int bad = 0;
    for (unsigned x = 0; x < 256; x++)
        if (led_linear16_to_srgb8(led_srgb8_to_linear16((uint8_t)x)) != x) bad++;
    CHECK_INT(bad, 0);
    CHECK_INT(led_srgb8_to_linear16(0), 0);
    CHECK_INT(led_srgb8_to_linear16(255), 65535);
    CHECK_INT(led_linear16_to_srgb8(0), 0);
    CHECK_INT(led_linear16_to_srgb8(65535), 255);
    int prev = 0;
    for (unsigned v = 0; v < 65536; v += 3) {
        int s = led_linear16_to_srgb8((uint16_t)v);
        if (s < prev) bad++;
        prev = s;
    }
    CHECK_INT(bad, 0);
}

/* AC15 */
static void ref_oklab(double r, double g, double b, double out[3])
{
    double l = 0.4122214708 * r + 0.5363325363 * g + 0.0514459929 * b;
    double m = 0.2119034982 * r + 0.6806995451 * g + 0.1073969566 * b;
    double s = 0.0883024619 * r + 0.2817188376 * g + 0.6299787005 * b;
    double l_ = cbrt(l), m_ = cbrt(m), s_ = cbrt(s);
    out[0] = 0.2104542553 * l_ + 0.7936177850 * m_ - 0.0040720468 * s_;
    out[1] = 1.9779984951 * l_ - 2.4285922050 * m_ + 0.4505937099 * s_;
    out[2] = 0.0259040371 * l_ + 0.7827717662 * m_ - 0.8086757660 * s_;
}

static uint32_t s_seed = 99u;
static uint32_t rnd(void)
{
    s_seed = s_seed * 1664525u + 1013904223u;
    return s_seed >> 8;
}

static void test_oklab_accuracy(void)
{
    double worst = 0;
    int bad = 0;
    for (int i = 0; i < 4096; i++) {
        led_rgb16_t c = { (uint16_t)rnd(), (uint16_t)rnd(), (uint16_t)rnd() };
        double ref[3];
        ref_oklab(c.r / 65535.0, c.g / 65535.0, c.b / 65535.0, ref);
        led_oklab_t o = led_rgb16_to_oklab(c);
        double got[3] = { o.l / 65536.0, o.a / 65536.0, o.b / 65536.0 };
        for (int k = 0; k < 3; k++) {
            double e = fabs(got[k] - ref[k]);
            if (e > worst) worst = e;
            if (e > 0.005) bad++;
        }
    }
    printf("led_rgb16_to_oklab worst component error: %.6f\n", worst);
    CHECK_INT(bad, 0);
}

static void test_oklab_round_trip(void)
{
    int worst = 0, bad = 0;
    for (int r = 0; r < 16; r++)
        for (int g = 0; g < 16; g++)
            for (int b = 0; b < 16; b++) {
                led_rgb8_t a = { (uint8_t)(r * 17), (uint8_t)(g * 17), (uint8_t)(b * 17) };
                led_rgb8_t back = led_rgb16_to_rgb8(led_oklab_to_rgb16(led_rgb16_to_oklab(led_rgb8_to_rgb16(a))));
                int d = abs(a.r - back.r);
                if (abs(a.g - back.g) > d) d = abs(a.g - back.g);
                if (abs(a.b - back.b) > d) d = abs(a.b - back.b);
                if (d > worst) worst = d;
                if (d > 2) bad++;
            }
    printf("OKLab 16^3 round trip worst 8-bit error: %d\n", worst);
    CHECK_INT(bad, 0);
}

static void test_oklch(void)
{
    int bad = 0;
    for (int i = 0; i < 2000; i++) {
        led_rgb16_t c = { (uint16_t)rnd(), (uint16_t)rnd(), (uint16_t)rnd() };
        led_oklab_t lab = led_rgb16_to_oklab(c);
        led_oklab_t back = led_oklch_to_oklab(led_oklab_to_oklch(lab));
        if (abs(back.l - lab.l) > 1) bad++;
        if (abs(back.a - lab.a) > 120 || abs(back.b - lab.b) > 120) bad++;
    }
    CHECK_INT(bad, 0);
    led_oklab_t east = { 20000, 10000, 0 }, north = { 20000, 0, 10000 }, west = { 20000, -10000, 0 };
    CHECK(abs((int)led_oklab_to_oklch(east).h - 0) <= 4);
    CHECK(abs((int)led_oklab_to_oklch(north).h - 16384) <= 4);
    CHECK(abs((int)led_oklab_to_oklch(west).h - 32768) <= 4);
    CHECK_INT(led_oklab_to_oklch(east).c, 10000);
}

int main(void)
{
    test_rainbow();
    test_spectrum();
    test_hsv_round_trip();
    test_hsv16();
    test_linear_light();
    test_oklab_accuracy();
    test_oklab_round_trip();
    test_oklch();
    return t_report("test_led_color");
}
