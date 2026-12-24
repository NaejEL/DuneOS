#include "duneos/screen_idle.h"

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
    s->display_locked = false;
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
        s->swallow_key = (ev->type == INPUT_EV_KEY && ev->value == INPUT_VAL_PRESS);
        s->swallow_code = ev->code;
        *deliver = false;
        return SCREEN_IDLE_TO_ON;
    }

    *deliver = true;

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

void screen_idle_set_display_lock(screen_idle_t *s, bool held, uint32_t now_ms)
{
    if (s->display_locked && !held)
        s->last_ms = now_ms;
    s->display_locked = held;
}

screen_idle_transition_t screen_idle_tick(screen_idle_t *s, uint32_t now_ms)
{
    if (s->state != SCREEN_IDLE_ON || s->timeout_s == 0 || s->display_locked)
        return SCREEN_IDLE_NO_CHANGE;
    if ((uint32_t)(now_ms - s->last_ms) >= s->timeout_s * 1000u) {
        s->state = SCREEN_IDLE_OFF;
        return SCREEN_IDLE_TO_OFF;
    }
    return SCREEN_IDLE_NO_CHANGE;
}
