/*
 * HAL-LL-01 AC9 — the LEDC divider arithmetic of hal_pwm.c (ll_pwm_div.h, no SDK header),
 * against the formula of ESP-IDF 6.1.1 esp_driver_ledc/src/ledc.c:494 written out here.
 */

#include <errno.h>
#include <stdint.h>

#include "ll_pwm_div.h"
#include "tassert.h"

#define LEDC_FRACTIONAL_BITS 8

static uint32_t driver_formula(uint32_t src_clk_freq, int freq_hz, uint32_t precision)
{
    return (uint32_t)((((uint64_t)src_clk_freq << LEDC_FRACTIONAL_BITS) + freq_hz * precision / 2) /
                      (freq_hz * precision));
}

static void test_the_two_documented_dividers(void)
{
    uint32_t div = 0;
    CHECK_INT(ll_pwm_divider(80000000u, 1000u, 10, &div), 0);
    CHECK_INT(div, 20000);
    CHECK_INT(ll_pwm_divider(40000000u, 1000u, 10, &div), 0);
    CHECK_INT(div, 10000);
}

static void test_every_frequency_of_the_bspgen_range_equals_the_driver_formula(void)
{
    static const uint32_t clocks[] = { 80000000u, 40000000u };
    for (unsigned c = 0; c < 2; c++) {
        for (uint32_t f = 100; f <= 20000; f++) {
            uint32_t div = 0;
            CHECK_INT(ll_pwm_divider(clocks[c], f, 10, &div), 0);
            CHECK_INT(div, driver_formula(clocks[c], (int)f, 1u << 10));
        }
    }
}

static void test_a_divider_outside_the_valid_range_is_refused(void)
{
    uint32_t div = 77;

    /* 255 is the last invalid value: the integer part must be at least 1. */
    CHECK(!ll_pwm_div_valid(0));
    CHECK(!ll_pwm_div_valid(255));
    CHECK(ll_pwm_div_valid(256));
    CHECK(ll_pwm_div_valid(0x3FFFF));
    CHECK(!ll_pwm_div_valid(0x40000));

    /* 80 MHz at 20 kHz and 10 bits gives 1000; at 400 kHz it gives 50, refused. */
    CHECK_INT(ll_pwm_divider(80000000u, 400000u, 10, &div), -EINVAL);
    CHECK_INT(div, 77);
    /* 80 MHz at 60 Hz and 10 bits overflows the 18 bits of the divider. */
    CHECK_INT(ll_pwm_divider(80000000u, 60u, 10, &div), -EINVAL);
    CHECK_INT(div, 77);
}

static void test_a_degenerate_request_is_refused(void)
{
    uint32_t div = 0;
    CHECK_INT(ll_pwm_divider(0u, 1000u, 10, &div), -EINVAL);
    CHECK_INT(ll_pwm_divider(80000000u, 0u, 10, &div), -EINVAL);
    CHECK_INT(ll_pwm_divider(80000000u, 1000u, 0, &div), -EINVAL);
}

int main(void)
{
    test_the_two_documented_dividers();
    test_every_frequency_of_the_bspgen_range_equals_the_driver_formula();
    test_a_divider_outside_the_valid_range_is_refused();
    test_a_degenerate_request_is_refused();
    return t_report("test_hal_ll_pwm");
}
