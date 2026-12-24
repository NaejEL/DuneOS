#pragma once

/*
 * LEDC timer divider arithmetic, with no SDK header so the host suite compiles it.
 * The formula and the validity range are those of ESP-IDF 6.1.1 esp_driver_ledc/src/ledc.c
 * (ledc_calculate_divisor :467-496, LEDC_IS_DIV_INVALID :104); the 8 fractional bits are
 * LEDC_LL_FRACTIONAL_BITS of every chip.
 */

#include <errno.h>
#include <stdint.h>

#define LL_PWM_FRACTIONAL_BITS 8u
#define LL_PWM_FRACTIONAL_MAX  ((1u << LL_PWM_FRACTIONAL_BITS) - 1u)
#define LL_PWM_DIV_MAX         0x3FFFFu

static inline uint32_t ll_pwm_div_calc(uint32_t src_hz, uint32_t freq_hz, unsigned res_bits)
{
    uint64_t precision = (uint64_t)1 << res_bits;
    uint64_t step = (uint64_t)freq_hz * precision;
    return (uint32_t)((((uint64_t)src_hz << LL_PWM_FRACTIONAL_BITS) + step / 2) / step);
}

static inline int ll_pwm_div_valid(uint32_t div)
{
    return div > LL_PWM_FRACTIONAL_MAX && div <= LL_PWM_DIV_MAX;
}

/* 0 and *div set, or -EINVAL when the source cannot make freq_hz at this resolution. */
static inline int ll_pwm_divider(uint32_t src_hz, uint32_t freq_hz, unsigned res_bits,
                                 uint32_t *div)
{
    if (src_hz == 0 || freq_hz == 0 || res_bits == 0 || res_bits >= 32)
        return -EINVAL;
    uint32_t d = ll_pwm_div_calc(src_hz, freq_hz, res_bits);
    if (!ll_pwm_div_valid(d))
        return -EINVAL;
    *div = d;
    return 0;
}
