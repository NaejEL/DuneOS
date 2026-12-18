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

static void case_touch_contact_swallowed_whole(void)
{
    screen_idle_t s;
    screen_idle_init(&s, 5, 0);
    to_off(&s, 5000);
    CHECK(!delivered(&s, ev(6000, INPUT_EV_KEY, BTN_TOUCH, INPUT_VAL_PRESS), NULL));
    CHECK(!delivered(&s, ev(6000, INPUT_EV_ABS, ABS_X, 100), NULL));
    CHECK(!delivered(&s, ev(6000, INPUT_EV_ABS, ABS_Y, 200), NULL));
    CHECK(!delivered(&s, ev(6000, INPUT_EV_SYN, SYN_REPORT, 0), NULL));
    for (int i = 1; i <= 5; i++) {
        CHECK(!delivered(&s, ev(6000 + 10 * i, INPUT_EV_ABS, ABS_Y, 200 + i), NULL));
        CHECK(!delivered(&s, ev(6000 + 10 * i, INPUT_EV_SYN, SYN_REPORT, 0), NULL));
    }
    /* well past the wake grace: still the same contact */
    CHECK(!delivered(&s, ev(7000, INPUT_EV_ABS, ABS_X, 120), NULL));
    CHECK(!delivered(&s, ev(7000, INPUT_EV_SYN, SYN_REPORT, 0), NULL));
    CHECK(!delivered(&s, ev(7100, INPUT_EV_KEY, BTN_TOUCH, INPUT_VAL_RELEASE), NULL));
    CHECK(!delivered(&s, ev(7100, INPUT_EV_SYN, SYN_REPORT, 0), NULL));

    CHECK(delivered(&s, ev(8000, INPUT_EV_KEY, BTN_TOUCH, INPUT_VAL_PRESS), NULL));
    CHECK(delivered(&s, ev(8000, INPUT_EV_ABS, ABS_X, 100), NULL));
    CHECK(delivered(&s, ev(8000, INPUT_EV_ABS, ABS_Y, 200), NULL));
    CHECK(delivered(&s, ev(8000, INPUT_EV_SYN, SYN_REPORT, 0), NULL));
    CHECK(delivered(&s, ev(8100, INPUT_EV_KEY, BTN_TOUCH, INPUT_VAL_RELEASE), NULL));
    CHECK(delivered(&s, ev(8100, INPUT_EV_SYN, SYN_REPORT, 0), NULL));
}

static void case_touch_lost_release_does_not_swallow_next_contact(void)
{
    screen_idle_t s;
    screen_idle_init(&s, 5, 0);
    to_off(&s, 5000);
    CHECK(!delivered(&s, ev(6000, INPUT_EV_KEY, BTN_TOUCH, INPUT_VAL_PRESS), NULL));
    CHECK(delivered(&s, ev(9000, INPUT_EV_KEY, BTN_TOUCH, INPUT_VAL_PRESS), NULL));
    CHECK(delivered(&s, ev(9000, INPUT_EV_ABS, ABS_X, 1), NULL));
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
    case_touch_contact_swallowed_whole();
    case_touch_lost_release_does_not_swallow_next_contact();
    case_ms_wrap();
    case_set_timeout_restarts_not_state();
    return t_report("test_screen_idle");
}
