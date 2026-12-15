#pragma once

#include <stdbool.h>
#include <stdint.h>

/* Pure percent -> hardware mapping of the backlight driver (SETTINGS-04).
 * No SDK header, so tests/host builds it with the host compiler. */

#define BACKLIGHT_PERCENT_MAX  100u
#define BACKLIGHT_PULSE_STEPS  16u

/* Duty for `pct` of `max_duty`; 0 % is the idle level, which is `max_duty`
 * on an active-low line. */
uint32_t backlight_duty(uint32_t pct, uint32_t max_duty, bool active_low);

/* Pulse-counted driver step: 0 for 0 %, else 1..BACKLIGHT_PULSE_STEPS, never
 * below 1 for a non-zero percentage. */
unsigned backlight_pulse_step(uint32_t pct);

/* Pulses taking the chip from step `from` to step `to`, each pulse stepping
 * down one and wrapping from 1 to BACKLIGHT_PULSE_STEPS. 0 when either step
 * is outside 1..BACKLIGHT_PULSE_STEPS. */
unsigned backlight_pulse_count(unsigned from, unsigned to);
