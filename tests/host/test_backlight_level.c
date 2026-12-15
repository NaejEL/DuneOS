/*
 * kernel/duneos_kernel/src/drivers/backlight/backlight_level.c — the
 * backlight driver's percent -> hardware mapping, compiled from the shipped
 * source with no SDK header.
 */

#include "backlight_level.h"
#include "tassert.h"

#define LEDC_MAX_DUTY 1023u

static void test_duty_active_high(void)
{
    CHECK_INT(backlight_duty(0, LEDC_MAX_DUTY, false), 0);
    CHECK_INT(backlight_duty(100, LEDC_MAX_DUTY, false), LEDC_MAX_DUTY);
    CHECK_INT(backlight_duty(50, LEDC_MAX_DUTY, false), 511);
    CHECK_INT(backlight_duty(500, LEDC_MAX_DUTY, false), LEDC_MAX_DUTY);

    uint32_t prev = 0;
    for (uint32_t p = 0; p <= 100; p++) {
        uint32_t d = backlight_duty(p, LEDC_MAX_DUTY, false);
        CHECK(d >= prev);
        CHECK(d <= LEDC_MAX_DUTY);
        prev = d;
    }
}

static void test_duty_active_low(void)
{
    CHECK_INT(backlight_duty(0, LEDC_MAX_DUTY, true), LEDC_MAX_DUTY);
    CHECK_INT(backlight_duty(100, LEDC_MAX_DUTY, true), 0);

    uint32_t prev = LEDC_MAX_DUTY;
    for (uint32_t p = 0; p <= 100; p++) {
        uint32_t d = backlight_duty(p, LEDC_MAX_DUTY, true);
        CHECK(d <= prev);
        CHECK_INT(d + backlight_duty(p, LEDC_MAX_DUTY, false), LEDC_MAX_DUTY);
        prev = d;
    }
}

static void test_pulse_step(void)
{
    CHECK_INT(backlight_pulse_step(0), 0);
    CHECK_INT(backlight_pulse_step(1), 1);
    CHECK_INT(backlight_pulse_step(100), BACKLIGHT_PULSE_STEPS);
    CHECK_INT(backlight_pulse_step(101), BACKLIGHT_PULSE_STEPS);
    CHECK_INT(backlight_pulse_step(50), 8);

    unsigned prev = 0;
    for (uint32_t p = 1; p <= 100; p++) {
        unsigned s = backlight_pulse_step(p);
        CHECK(s >= 1);
        CHECK(s <= BACKLIGHT_PULSE_STEPS);
        CHECK(s >= prev);
        prev = s;
    }
}

static void test_pulse_count(void)
{
    CHECK_INT(backlight_pulse_count(16, 16), 0);
    CHECK_INT(backlight_pulse_count(16, 15), 1);
    CHECK_INT(backlight_pulse_count(16, 1), 15);
    CHECK_INT(backlight_pulse_count(1, 16), 1);
    CHECK_INT(backlight_pulse_count(1, 15), 2);
    CHECK_INT(backlight_pulse_count(5, 9), 12);

    for (unsigned from = 1; from <= BACKLIGHT_PULSE_STEPS; from++) {
        for (unsigned to = 1; to <= BACKLIGHT_PULSE_STEPS; to++) {
            unsigned n = backlight_pulse_count(from, to);
            CHECK(n < BACKLIGHT_PULSE_STEPS);
            CHECK_INT(n == 0, from == to);
            unsigned step = from;
            for (unsigned i = 0; i < n; i++)
                step = step == 1 ? BACKLIGHT_PULSE_STEPS : step - 1;
            CHECK_INT(step, to);
        }
    }

    CHECK_INT(backlight_pulse_count(0, 5), 0);
    CHECK_INT(backlight_pulse_count(5, 0), 0);
    CHECK_INT(backlight_pulse_count(17, 5), 0);
    CHECK_INT(backlight_pulse_count(5, 17), 0);
}

int main(void)
{
    test_duty_active_high();
    test_duty_active_low();
    test_pulse_step();
    test_pulse_count();
    return t_report("test_backlight_level");
}
