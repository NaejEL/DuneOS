/* LED-01 AC15 and AC18: perceptual midpoints and gamma-correct fades, with the
 * numbers printed so docs/dev/sdk/led.md can quote them. */
#include "tassert.h"
#include "duneos/led.h"

#include <math.h>

static double lin_of(int c8)
{
    double c = c8 / 255.0;
    return c <= 0.04045 ? c / 12.92 : pow((c + 0.055) / 1.055, 2.4);
}

static double ref_l(double r, double g, double b)
{
    double l = cbrt(0.4122214708 * r + 0.5363325363 * g + 0.0514459929 * b);
    double m = cbrt(0.2119034982 * r + 0.6806995451 * g + 0.1073969566 * b);
    double s = cbrt(0.0883024619 * r + 0.2817188376 * g + 0.6299787005 * b);
    return 0.2104542553 * l + 0.7936177850 * m - 0.0040720468 * s;
}

static double l_of_rgb16(led_rgb16_t c)
{
    return ref_l(c.r / 65535.0, c.g / 65535.0, c.b / 65535.0);
}

static double l_of_srgb8(led_rgb8_t c)
{
    return ref_l(lin_of(c.r), lin_of(c.g), lin_of(c.b));
}

static void midpoint(const char *name, led_rgb8_t a, led_rgb8_t b)
{
    double mean = (l_of_srgb8(a) + l_of_srgb8(b)) / 2.0;
    led_rgb16_t mid = led_mix(led_rgb8_to_rgb16(a), led_rgb8_to_rgb16(b), 32768, LED_SPACE_OKLAB,
                              LED_HUE_SHORTEST);
    double ok_err = fabs(l_of_rgb16(mid) - mean);
    led_rgb8_t naive = led_blend_rgb8(a, b, 128);
    double naive_err = fabs(l_of_srgb8(naive) - mean);
    printf("midpoint %-12s OKLab-mode error %.4f   sRGB-byte lerp error %.4f\n", name, ok_err, naive_err);
    CHECK(ok_err <= 0.015);
    CHECK(naive_err >= 0.08);
}

static void test_midpoints(void)
{
    midpoint("blue-yellow", (led_rgb8_t){ 0, 0, 255 }, (led_rgb8_t){ 255, 255, 0 });
    midpoint("red-green", (led_rgb8_t){ 255, 0, 0 }, (led_rgb8_t){ 0, 255, 0 });
}

static void fade_case(const char *name, led_rgb8_t c)
{
    led_rgb16_t lin = led_rgb8_to_rgb16(c);
    led_rgb16_t half = lin;
    led_fade_to_black_by_rgb16(&half, 1, 128);   /* keeps (127 + 1) / 256 = half of the light */
    double keep = 0.5;
    double ref = ref_l(lin_of(c.r) * keep, lin_of(c.g) * keep, lin_of(c.b) * keep);
    double lin_err = fabs(l_of_rgb16(half) - ref);

    led_rgb8_t bytes = c;
    led_fade_to_black_by_rgb8(&bytes, 1, 128);
    double byte_err = fabs(l_of_srgb8(bytes) - ref);
    printf("fade 50%% %-8s linear16 L error %.4f   sRGB-byte L error %.4f\n", name, lin_err, byte_err);
    CHECK(lin_err <= 0.02);
    CHECK(byte_err >= 0.1);
}

static void test_gamma_correct_fade(void)
{
    fade_case("white", (led_rgb8_t){ 255, 255, 255 });
    fade_case("orange", (led_rgb8_t){ 255, 160, 40 });
    fade_case("sky", (led_rgb8_t){ 120, 200, 255 });
}

int main(void)
{
    test_midpoints();
    test_gamma_correct_fade();
    return t_report("test_led_perceptual");
}
