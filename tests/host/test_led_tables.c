/* LED-01 AC14: every committed constant table equals its double-precision definition. */
#include "tassert.h"
#include "duneos/led.h"

#include <math.h>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

static double srgb_to_linear(int c8)
{
    double c = c8 / 255.0;
    return c <= 0.04045 ? c / 12.92 : pow((c + 0.055) / 1.055, 2.4);
}

static void test_tables(void)
{
    int bad = 0;
    for (int x = 0; x < 256; x++) {
        if (led_tab_srgb_lin16[x] != (uint16_t)lround(65535.0 * srgb_to_linear(x))) bad++;
        if (led_tab_gamma8[x] != (uint8_t)lround(255.0 * pow(x / 255.0, 2.8))) bad++;
        if (led_gamma8((uint8_t)x) != led_tab_gamma8[x]) bad++;
    }
    CHECK_INT(bad, 0);
    for (int k = 0; k < 65; k++)
        if (led_tab_sin_quarter[k] != (uint16_t)lround(32767.0 * sin(k * M_PI / 128.0))) bad++;
    for (int i = 0; i < 14; i++)
        if (led_tab_atan_turn[i] != (uint16_t)lround(atan(pow(2.0, -i)) / (2 * M_PI) * 65536.0)) bad++;
    CHECK_INT(bad, 0);
}

static void test_table_shape(void)
{
    for (int x = 1; x < 256; x++) {
        CHECK(led_tab_srgb_lin16[x] > led_tab_srgb_lin16[x - 1]);
        CHECK(led_tab_gamma8[x] >= led_tab_gamma8[x - 1]);
    }
    CHECK_INT(led_tab_gamma8[0], 0);
    CHECK_INT(led_tab_gamma8[255], 255);
    CHECK_INT(led_tab_sin_quarter[64], 32767);
}

int main(void)
{
    test_tables();
    test_table_shape();
    return t_report("test_led_tables");
}
