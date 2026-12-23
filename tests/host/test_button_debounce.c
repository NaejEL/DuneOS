/*
 * INPUT-ISR-01: the button debounce, compiled from the SHIPPED
 * kernel/duneos_kernel/src/drivers/input/btn_debounce.c.
 */

#include <stdint.h>

#include "btn_debounce.h"
#include "tassert.h"

#define WINDOW 10u

static btn_deb_event_t feed(btn_deb_t *b, bool pressed, uint32_t at)
{
    return btn_deb_sample(b, pressed, at, WINDOW);
}

static void case_bounce_shorter_than_window_emits_nothing(void)
{
    btn_deb_t b;
    btn_deb_init(&b);

    CHECK_INT(feed(&b, true, 100).kind, BTN_DEB_NONE);
    CHECK(btn_deb_pending(&b));
    CHECK_INT(feed(&b, false, 100 + WINDOW - 1).kind, BTN_DEB_NONE);
    CHECK(!btn_deb_pending(&b));
    CHECK_INT(feed(&b, false, 100 + 2 * WINDOW).kind, BTN_DEB_NONE);
    CHECK(!b.reported);
}

static void case_chatter_then_settle_is_one_press(void)
{
    btn_deb_t b;
    btn_deb_init(&b);

    CHECK_INT(feed(&b, true, 0).kind, BTN_DEB_NONE);
    CHECK_INT(feed(&b, false, 2).kind, BTN_DEB_NONE);
    CHECK_INT(feed(&b, true, 3).kind, BTN_DEB_NONE);
    btn_deb_event_t ev = feed(&b, true, 3 + WINDOW);
    CHECK_INT(ev.kind, BTN_DEB_PRESS);
    CHECK_INT(ev.time_ms, 3);
}

static void case_clean_press_and_release(void)
{
    btn_deb_t b;
    btn_deb_init(&b);

    CHECK_INT(feed(&b, true, 1000).kind, BTN_DEB_NONE);
    btn_deb_event_t press = feed(&b, true, 1000 + WINDOW);
    CHECK_INT(press.kind, BTN_DEB_PRESS);
    CHECK_INT(press.time_ms, 1000);

    CHECK_INT(feed(&b, false, 1800).kind, BTN_DEB_NONE);
    btn_deb_event_t release = feed(&b, false, 1800 + WINDOW);
    CHECK_INT(release.kind, BTN_DEB_RELEASE);
    CHECK_INT(release.time_ms, 1800);
}

static void case_press_held_across_window_is_one_press(void)
{
    btn_deb_t b;
    btn_deb_init(&b);

    int presses = 0;
    for (uint32_t t = 0; t < 20 * WINDOW; t += 3) {
        btn_deb_event_t ev = feed(&b, true, t);
        CHECK(ev.kind != BTN_DEB_RELEASE);
        if (ev.kind == BTN_DEB_PRESS)
            presses++;
    }
    CHECK_INT(presses, 1);
}

static void case_adopted_press_swallows_its_release(void)
{
    btn_deb_t b;
    btn_deb_init(&b);

    btn_deb_adopt(&b, true);
    CHECK_INT(feed(&b, true, 50).kind, BTN_DEB_NONE);
    CHECK(!btn_deb_pending(&b));

    CHECK_INT(feed(&b, false, 500).kind, BTN_DEB_NONE);
    CHECK_INT(feed(&b, false, 500 + WINDOW).kind, BTN_DEB_NONE);
    CHECK(!b.reported);

    CHECK_INT(feed(&b, true, 900).kind, BTN_DEB_NONE);
    CHECK_INT(feed(&b, true, 900 + WINDOW).kind, BTN_DEB_PRESS);
}

static void case_adopted_release_is_silent(void)
{
    btn_deb_t b;
    btn_deb_init(&b);

    btn_deb_adopt(&b, true);
    btn_deb_adopt(&b, false);
    CHECK_INT(feed(&b, false, 10).kind, BTN_DEB_NONE);
    CHECK(!b.swallow_release);
}

static void case_clock_wrap(void)
{
    btn_deb_t b;
    btn_deb_init(&b);

    uint32_t t0 = UINT32_MAX - 3u;
    CHECK_INT(feed(&b, true, t0).kind, BTN_DEB_NONE);
    btn_deb_event_t ev = feed(&b, true, t0 + WINDOW);
    CHECK_INT(ev.kind, BTN_DEB_PRESS);
    CHECK_INT(ev.time_ms, t0);
}

int main(void)
{
    case_bounce_shorter_than_window_emits_nothing();
    case_chatter_then_settle_is_one_press();
    case_clean_press_and_release();
    case_press_held_across_window_is_one_press();
    case_adopted_press_swallows_its_release();
    case_adopted_release_is_silent();
    case_clock_wrap();
    return t_report("test_button_debounce");
}
