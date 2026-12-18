#include "duneos/screen_idle.h"

/* The touch contact swallow exists only on a board with a touchscreen, so the
 * boards without one keep their bytes (ADR 073). board_config.h is on the
 * kernel's include path; the host test defines the macro itself. */
#if defined(__has_include)
#if __has_include("board_config.h")
#include "board_config.h"
#endif
#endif

static uint32_t clamp_timeout(uint32_t timeout_s)
{
    return timeout_s > SCREEN_IDLE_MAX_TIMEOUT_S ? SCREEN_IDLE_MAX_TIMEOUT_S : timeout_s;
}

void screen_idle_init(screen_idle_t *s, uint32_t timeout_s, uint32_t now_ms)
{
    s->state       = SCREEN_IDLE_ON;
    s->timeout_s   = clamp_timeout(timeout_s);
    s->last_ms     = now_ms;
    s->wake_ms     = 0;
    s->swallow_code = 0;
    s->wake_grace  = false;
    s->swallow_key = false;
#ifdef DUNEOS_INPUT_HAS_TOUCH
    s->swallow_touch = false;
    s->swallow_syn = false;
#endif
}

void screen_idle_set_timeout(screen_idle_t *s, uint32_t timeout_s, uint32_t now_ms)
{
    s->timeout_s = clamp_timeout(timeout_s);
    s->last_ms   = now_ms;
}

screen_idle_transition_t screen_idle_event(screen_idle_t *s, const input_event_t *ev,
                                           bool *deliver)
{
    uint32_t now = ev->time_ms;
    s->last_ms = now;

    if (s->state == SCREEN_IDLE_OFF) {
        s->state       = SCREEN_IDLE_ON;
        s->wake_ms     = now;
        s->wake_grace  = true;
#ifdef DUNEOS_INPUT_HAS_TOUCH
        s->swallow_touch = (ev->type == INPUT_EV_KEY && ev->code == BTN_TOUCH &&
                            ev->value == INPUT_VAL_PRESS);
#endif
        s->swallow_key = (ev->type == INPUT_EV_KEY && ev->value == INPUT_VAL_PRESS &&
                          !s->swallow_touch);
        s->swallow_code = ev->code;
#ifdef DUNEOS_INPUT_HAS_TOUCH
        s->swallow_syn = false;
#endif
        *deliver = false;
        return SCREEN_IDLE_TO_ON;
    }

    *deliver = true;

#ifdef DUNEOS_INPUT_HAS_TOUCH
    if (s->swallow_touch || s->swallow_syn) {
        if (ev->type == INPUT_EV_ABS) {
            *deliver = false;
        } else if (ev->type == INPUT_EV_SYN) {
            *deliver = false;
            s->swallow_syn = false;
        } else if (ev->type == INPUT_EV_KEY && ev->code == BTN_TOUCH) {
            if (ev->value == INPUT_VAL_PRESS) {
                /* A new contact: the one that woke the screen lost its release. */
                s->swallow_touch = false;
                s->swallow_syn = false;
            } else {
                *deliver = false;
            }
            if (ev->value == INPUT_VAL_RELEASE) {
                s->swallow_touch = false;
                s->swallow_syn = true;
            }
        }
        if (!*deliver)
            return SCREEN_IDLE_NO_CHANGE;
    }
#endif

    if (s->wake_grace && (uint32_t)(now - s->wake_ms) >= SCREEN_IDLE_WAKE_GRACE_MS)
        s->wake_grace = false;

    if (ev->type == INPUT_EV_REL && s->wake_grace) {
        *deliver = false;
    } else if (ev->type == INPUT_EV_KEY && s->swallow_key && ev->code == s->swallow_code) {
        if (ev->value == INPUT_VAL_REPEAT) {
            *deliver = false;
        } else if (ev->value == INPUT_VAL_RELEASE) {
            *deliver = false;
            s->swallow_key = false;
        } else {
            s->swallow_key = false;
        }
    }
    return SCREEN_IDLE_NO_CHANGE;
}

screen_idle_transition_t screen_idle_tick(screen_idle_t *s, uint32_t now_ms)
{
    if (s->state != SCREEN_IDLE_ON || s->timeout_s == 0)
        return SCREEN_IDLE_NO_CHANGE;
    if ((uint32_t)(now_ms - s->last_ms) >= s->timeout_s * 1000u) {
        s->state = SCREEN_IDLE_OFF;
        return SCREEN_IDLE_TO_OFF;
    }
    return SCREEN_IDLE_NO_CHANGE;
}
