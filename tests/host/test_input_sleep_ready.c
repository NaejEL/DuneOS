/*
 * INPUT-ISR-01: the sleep-ready decision of the input sources, compiled from the
 * SHIPPED kernel/duneos_kernel/src/drivers/input/input_sleep.c.
 */

#include "input_sleep.h"
#include "tassert.h"

static void case_enters_only_on_idle_to_off(void)
{
    input_sleep_t s;
    input_sleep_init(&s, false);

    CHECK_INT(input_sleep_step(&s, SCREEN_IDLE_NO_CHANGE, false), INPUT_SLEEP_STAY);
    CHECK_INT(input_sleep_step(&s, SCREEN_IDLE_TO_ON, false), INPUT_SLEEP_STAY);
    CHECK_INT(input_sleep_step(&s, SCREEN_IDLE_NO_CHANGE, true), INPUT_SLEEP_STAY);
    CHECK(!s.ready);

    CHECK_INT(input_sleep_step(&s, SCREEN_IDLE_TO_OFF, false), INPUT_SLEEP_ENTER);
    CHECK(s.ready);
}

static void case_stays_ready_until_something_happens(void)
{
    input_sleep_t s;
    input_sleep_init(&s, false);
    input_sleep_step(&s, SCREEN_IDLE_TO_OFF, false);

    CHECK_INT(input_sleep_step(&s, SCREEN_IDLE_NO_CHANGE, false), INPUT_SLEEP_STAY);
    CHECK_INT(input_sleep_step(&s, SCREEN_IDLE_TO_OFF, false), INPUT_SLEEP_STAY);
    CHECK(s.ready);
}

static void case_leaves_on_input(void)
{
    input_sleep_t s;
    input_sleep_init(&s, false);
    input_sleep_step(&s, SCREEN_IDLE_TO_OFF, false);

    CHECK_INT(input_sleep_step(&s, SCREEN_IDLE_NO_CHANGE, true), INPUT_SLEEP_LEAVE);
    CHECK(!s.ready);
}

static void case_leaves_on_idle_to_on(void)
{
    input_sleep_t s;
    input_sleep_init(&s, false);
    input_sleep_step(&s, SCREEN_IDLE_TO_OFF, false);

    CHECK_INT(input_sleep_step(&s, SCREEN_IDLE_TO_ON, false), INPUT_SLEEP_LEAVE);
    CHECK(!s.ready);
}

static void case_can_enter_again_after_leaving(void)
{
    input_sleep_t s;
    input_sleep_init(&s, false);

    for (int cycle = 0; cycle < 3; cycle++) {
        CHECK_INT(input_sleep_step(&s, SCREEN_IDLE_TO_OFF, false), INPUT_SLEEP_ENTER);
        CHECK_INT(input_sleep_step(&s, SCREEN_IDLE_TO_ON, false), INPUT_SLEEP_LEAVE);
    }
}

static void case_safe_boot_never_enters(void)
{
    input_sleep_t s;
    input_sleep_init(&s, true);

    CHECK_INT(input_sleep_step(&s, SCREEN_IDLE_TO_OFF, false), INPUT_SLEEP_STAY);
    CHECK_INT(input_sleep_step(&s, SCREEN_IDLE_TO_OFF, true), INPUT_SLEEP_STAY);
    CHECK_INT(input_sleep_step(&s, SCREEN_IDLE_TO_ON, true), INPUT_SLEEP_STAY);
    CHECK(!s.ready);
}

int main(void)
{
    case_enters_only_on_idle_to_off();
    case_stays_ready_until_something_happens();
    case_leaves_on_input();
    case_leaves_on_idle_to_on();
    case_can_enter_again_after_leaving();
    case_safe_boot_never_enters();
    return t_report("test_input_sleep_ready");
}
