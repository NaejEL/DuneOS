#pragma once

#include <stdbool.h>
#include <stdint.h>

/*
 * Button debounce from timestamps (INPUT-ISR-01).
 *
 * Pure: no ESP-IDF, no FreeRTOS, no lock. The caller serialises every call and
 * supplies the clock in milliseconds; all arithmetic is modulo 2^32.
 *
 * A level change is only believed once the line has held it for `window_ms`:
 * the first sample that disagrees with the reported level opens a window, any
 * sample that agrees with the reported level again closes it with nothing
 * emitted (a glitch), and the first disagreeing sample at least `window_ms`
 * after the window opened emits the transition, stamped with the time the
 * window opened — the edge, not the confirmation.
 */

typedef enum {
    BTN_DEB_NONE = 0,
    BTN_DEB_PRESS,
    BTN_DEB_RELEASE,
} btn_deb_kind_t;

typedef struct {
    btn_deb_kind_t kind;
    uint32_t       time_ms;
} btn_deb_event_t;

typedef struct {
    bool     reported;
    bool     pending;
    bool     swallow_release;
    uint32_t pending_ms;
} btn_deb_t;

void btn_deb_init(btn_deb_t *b);

btn_deb_event_t btn_deb_sample(btn_deb_t *b, bool pressed, uint32_t now_ms,
                               uint32_t window_ms);

/* Takes the level as already true without announcing it. A press adopted this
 * way (the line was found held when the button was re-armed) emits no PRESS, so
 * its RELEASE is swallowed too: a consumer never sees a release it has no press
 * for. */
void btn_deb_adopt(btn_deb_t *b, bool pressed);

bool btn_deb_pending(const btn_deb_t *b);
