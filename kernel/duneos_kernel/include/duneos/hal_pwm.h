#pragma once

/*
 * DuneOS Hardware Interface — PWM output (one channel, kernel-internal)
 *
 * Pure-C API: no SDK types. The ESP-IDF implementation lives in
 * arch/xtensa_esp32s3/hal/hal_pwm.c (LEDC). This is not /dev/pwmchip0
 * (ADR 021): it serves the backlight driver only.
 *
 * Returns: 0 on success, -errno on failure (ADR 001).
 */

#include <stdint.h>

/* Route `gpio_num` to a PWM channel at `freq_hz`. On success *max_duty is the
 * duty that means 100 %. */
int duneos_hal_pwm_init(int gpio_num, uint32_t freq_hz, uint32_t *max_duty);

/* Set the duty, 0..max_duty. */
int duneos_hal_pwm_set_duty(uint32_t duty);
