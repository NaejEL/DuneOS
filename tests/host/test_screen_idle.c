/*
 * kernel/duneos_kernel/src/power/screen_idle.c, compiled from the shipped
 * source: the inactivity decision of PWR-01, one assertion per case.
 */

#include <stdint.h>

#include "duneos/screen_idle.h"
#include "tassert.h"

static input_event_t ev(uint32_t t, uint8_t type, uint16_t code, int32_t value)
{
    input_event_t e = { .time_ms = t, .type = type, .code = code, .value = value };
    return e;
}

static bool delivered(screen_idle_t *s, input_event_t e, screen_idle_transition_t *tr)
{
    bool d = true;
    screen_idle_transition_t r = screen_idle_event(s, &e, &d);
    if (tr) *tr = r;
    return d;
}

static void to_off(screen_idle_t *s, uint32_t at)
{
    CHECK_INT(screen_idle_tick(s, at), SCREEN_IDLE_TO_OFF);
}

static void case_off_at_timeout(void)
{
    screen_idle_t s;
    screen_idle_init(&s, 10, 0);
    CHECK_INT(screen_idle_tick(&s, 9999), SCREEN_IDLE_NO_CHANGE);
    CHECK_INT(screen_idle_tick(&s, 10000), SCREEN_IDLE_TO_OFF);
    CHECK_INT(s.state, SCREEN_IDLE_OFF);
}

static void case_event_restarts_countdown(void)
{
    screen_idle_t s;
    screen_idle_init(&s, 10, 0);
    CHECK(delivered(&s, ev(4000, INPUT_EV_KEY, 'a', INPUT_VAL_PRESS), NULL));
    CHECK_INT(screen_idle_tick(&s, 13999), SCREEN_IDLE_NO_CHANGE);
    CHECK_INT(screen_idle_tick(&s, 14000), SCREEN_IDLE_TO_OFF);
}

static void case_zero_never_off(void)
{
    screen_idle_t s;
    screen_idle_init(&s, 0, 0);
    CHECK_INT(screen_idle_tick(&s, 10u * 3600u * 1000u), SCREEN_IDLE_NO_CHANGE);
    CHECK_INT(s.state, SCREEN_IDLE_ON);
    CHECK_INT(screen_idle_tick(&s, 0x7fffffffu), SCREEN_IDLE_NO_CHANGE);
}

static void case_on_delivers_all(void)
{
    screen_idle_t s;
    screen_idle_init(&s, 10, 0);
    bool all = delivered(&s, ev(1, INPUT_EV_KEY, 'a', INPUT_VAL_PRESS), NULL)
            && delivered(&s, ev(2, INPUT_EV_KEY, 'a', INPUT_VAL_REPEAT), NULL)
            && delivered(&s, ev(3, INPUT_EV_KEY, 'a', INPUT_VAL_RELEASE), NULL)
            && delivered(&s, ev(4, INPUT_EV_REL, REL_WHEEL, 1), NULL);
    CHECK(all);
}

static void case_off_first_event_wakes_and_drops(void)
{
    static const uint8_t types[] = { INPUT_EV_KEY, INPUT_EV_REL };
    int woke_dropped = 0;
    for (unsigned i = 0; i < 2; i++) {
        screen_idle_t s;
        screen_idle_transition_t tr;
        screen_idle_init(&s, 5, 0);
        to_off(&s, 5000);
        bool d = delivered(&s, ev(6000, types[i], 7, 1), &tr);
        if (!d && tr == SCREEN_IDLE_TO_ON && s.state == SCREEN_IDLE_ON) woke_dropped++;
    }
    CHECK_INT(woke_dropped, 2);
}

static void case_key_swallow(void)
{
    screen_idle_t s;
    screen_idle_init(&s, 5, 0);
    to_off(&s, 5000);
    CHECK(!delivered(&s, ev(6000, INPUT_EV_KEY, 'a', INPUT_VAL_PRESS), NULL));
    CHECK(!delivered(&s, ev(6500, INPUT_EV_KEY, 'a', INPUT_VAL_REPEAT), NULL));
    CHECK(!delivered(&s, ev(7000, INPUT_EV_KEY, 'a', INPUT_VAL_RELEASE), NULL));
    CHECK(delivered(&s, ev(7100, INPUT_EV_KEY, 'b', INPUT_VAL_PRESS), NULL));
    CHECK(delivered(&s, ev(7200, INPUT_EV_KEY, 'a', INPUT_VAL_PRESS), NULL));
}

static void case_other_press_while_swallowing(void)
{
    screen_idle_t s;
    screen_idle_init(&s, 5, 0);
    to_off(&s, 5000);
    CHECK(!delivered(&s, ev(6000, INPUT_EV_KEY, 'a', INPUT_VAL_PRESS), NULL));
    CHECK(delivered(&s, ev(6100, INPUT_EV_KEY, 'b', INPUT_VAL_PRESS), NULL));
    CHECK(!delivered(&s, ev(6200, INPUT_EV_KEY, 'a', INPUT_VAL_RELEASE), NULL));
}

static void case_rel_grace_window(void)
{
    screen_idle_t s;
    screen_idle_init(&s, 5, 0);
    to_off(&s, 5000);
    CHECK(!delivered(&s, ev(6000, INPUT_EV_REL, REL_WHEEL, 1), NULL));
    CHECK(!delivered(&s, ev(6000 + SCREEN_IDLE_WAKE_GRACE_MS - 1, INPUT_EV_REL, REL_WHEEL, 1), NULL));
    CHECK(delivered(&s, ev(6000 + SCREEN_IDLE_WAKE_GRACE_MS, INPUT_EV_REL, REL_WHEEL, 1), NULL));
    CHECK(delivered(&s, ev(6000 + SCREEN_IDLE_WAKE_GRACE_MS + 10, INPUT_EV_REL, REL_WHEEL, 1), NULL));
}

static void case_ms_wrap(void)
{
    screen_idle_t s;
    screen_idle_init(&s, 1, 0);
    CHECK(delivered(&s, ev(0xFFFFFF00u, INPUT_EV_KEY, 'a', INPUT_VAL_PRESS), NULL));
    CHECK_INT(screen_idle_tick(&s, 0xFFFFFF00u + 999u), SCREEN_IDLE_NO_CHANGE);
    CHECK_INT(screen_idle_tick(&s, 0xFFFFFF00u + 1000u), SCREEN_IDLE_TO_OFF);
}

static void case_set_timeout_restarts_not_state(void)
{
    screen_idle_t s;
    screen_idle_init(&s, 10, 0);
    screen_idle_set_timeout(&s, 3, 8000);
    CHECK_INT(screen_idle_tick(&s, 10999), SCREEN_IDLE_NO_CHANGE);
    CHECK_INT(screen_idle_tick(&s, 11000), SCREEN_IDLE_TO_OFF);
    screen_idle_set_timeout(&s, 20, 12000);
    CHECK_INT(s.state, SCREEN_IDLE_OFF);
    screen_idle_set_timeout(&s, 0, 13000);
    CHECK_INT(s.state, SCREEN_IDLE_OFF);
}

static void case_display_lock_holds_the_screen_on(void)
{
    screen_idle_t s;
    screen_idle_init(&s, 10, 0);
    screen_idle_set_display_lock(&s, true, 1000);
    CHECK_INT(screen_idle_tick(&s, 10000), SCREEN_IDLE_NO_CHANGE);
    CHECK_INT(screen_idle_tick(&s, 100000), SCREEN_IDLE_NO_CHANGE);
    CHECK_INT(s.state, SCREEN_IDLE_ON);
}

static void case_display_lock_release_restarts_the_countdown(void)
{
    screen_idle_t s;
    screen_idle_init(&s, 10, 0);
    screen_idle_set_display_lock(&s, true, 500);
    CHECK_INT(screen_idle_tick(&s, 50000), SCREEN_IDLE_NO_CHANGE);
    screen_idle_set_display_lock(&s, false, 50000);
    CHECK_INT(screen_idle_tick(&s, 50000 + 9999), SCREEN_IDLE_NO_CHANGE);
    CHECK_INT(screen_idle_tick(&s, 50000 + 10000), SCREEN_IDLE_TO_OFF);
}

static void case_display_lock_release_without_a_lock_changes_nothing(void)
{
    screen_idle_t s;
    screen_idle_init(&s, 10, 0);
    screen_idle_set_display_lock(&s, false, 7000);
    CHECK_INT(screen_idle_tick(&s, 10000), SCREEN_IDLE_TO_OFF);
}

static void case_display_lock_taken_while_off_does_not_light_the_screen(void)
{
    screen_idle_t s;
    screen_idle_init(&s, 10, 0);
    to_off(&s, 10000);
    screen_idle_set_display_lock(&s, true, 20000);
    CHECK_INT(s.state, SCREEN_IDLE_OFF);
    CHECK_INT(screen_idle_tick(&s, 90000), SCREEN_IDLE_NO_CHANGE);
    CHECK_INT(s.state, SCREEN_IDLE_OFF);
}

static void case_display_lock_leaves_input_decisions_alone(void)
{
    screen_idle_t s;
    screen_idle_init(&s, 10, 0);
    screen_idle_set_display_lock(&s, true, 0);
    CHECK(delivered(&s, ev(4000, INPUT_EV_KEY, 'a', INPUT_VAL_PRESS), NULL));
    screen_idle_set_display_lock(&s, false, 5000);
    to_off(&s, 15000);
    screen_idle_transition_t tr;
    screen_idle_set_display_lock(&s, true, 16000);
    CHECK(!delivered(&s, ev(20000, INPUT_EV_KEY, 'b', INPUT_VAL_PRESS), &tr));
    CHECK_INT(tr, SCREEN_IDLE_TO_ON);
    CHECK(!delivered(&s, ev(20100, INPUT_EV_KEY, 'b', INPUT_VAL_REPEAT), &tr));
    CHECK_INT(tr, SCREEN_IDLE_NO_CHANGE);
    CHECK(!delivered(&s, ev(20200, INPUT_EV_KEY, 'b', INPUT_VAL_RELEASE), &tr));
    CHECK(delivered(&s, ev(20300, INPUT_EV_KEY, 'c', INPUT_VAL_PRESS), &tr));
}

int main(void)
{
    case_off_at_timeout();
    case_event_restarts_countdown();
    case_zero_never_off();
    case_on_delivers_all();
    case_off_first_event_wakes_and_drops();
    case_key_swallow();
    case_other_press_while_swallowing();
    case_rel_grace_window();
    case_ms_wrap();
    case_set_timeout_restarts_not_state();
    case_display_lock_holds_the_screen_on();
    case_display_lock_release_restarts_the_countdown();
    case_display_lock_release_without_a_lock_changes_nothing();
    case_display_lock_taken_while_off_does_not_light_the_screen();
    case_display_lock_leaves_input_decisions_alone();
    return t_report("test_screen_idle");
}
