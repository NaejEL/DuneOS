#include "backlight_level.h"

uint32_t backlight_duty(uint32_t pct, uint32_t max_duty, bool active_low)
{
    if (pct > BACKLIGHT_PERCENT_MAX)
        pct = BACKLIGHT_PERCENT_MAX;
    uint32_t on = (uint32_t)(((uint64_t)pct * max_duty) / BACKLIGHT_PERCENT_MAX);
    return active_low ? max_duty - on : on;
}

unsigned backlight_pulse_step(uint32_t pct)
{
    if (pct == 0)
        return 0;
    if (pct > BACKLIGHT_PERCENT_MAX)
        pct = BACKLIGHT_PERCENT_MAX;
    return (unsigned)((pct * BACKLIGHT_PULSE_STEPS + BACKLIGHT_PERCENT_MAX - 1) /
                      BACKLIGHT_PERCENT_MAX);
}

unsigned backlight_pulse_count(unsigned from, unsigned to)
{
    if (from < 1 || from > BACKLIGHT_PULSE_STEPS ||
        to < 1 || to > BACKLIGHT_PULSE_STEPS)
        return 0;
    return (from + BACKLIGHT_PULSE_STEPS - to) % BACKLIGHT_PULSE_STEPS;
}
