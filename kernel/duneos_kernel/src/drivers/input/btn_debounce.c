#include "btn_debounce.h"

void btn_deb_init(btn_deb_t *b)
{
    b->reported        = false;
    b->pending         = false;
    b->swallow_release = false;
    b->pending_ms      = 0;
}

btn_deb_event_t btn_deb_sample(btn_deb_t *b, bool pressed, uint32_t now_ms,
                               uint32_t window_ms)
{
    btn_deb_event_t none = { BTN_DEB_NONE, 0 };

    if (pressed == b->reported) {
        b->pending = false;
        return none;
    }
    if (!b->pending) {
        b->pending    = true;
        b->pending_ms = now_ms;
        return none;
    }
    if ((uint32_t)(now_ms - b->pending_ms) < window_ms)
        return none;

    btn_deb_event_t ev = { pressed ? BTN_DEB_PRESS : BTN_DEB_RELEASE, b->pending_ms };
    b->reported = pressed;
    b->pending  = false;
    if (!pressed && b->swallow_release) {
        b->swallow_release = false;
        return none;
    }
    return ev;
}

void btn_deb_adopt(btn_deb_t *b, bool pressed)
{
    b->reported        = pressed;
    b->pending         = false;
    b->swallow_release = pressed;
}

bool btn_deb_pending(const btn_deb_t *b)
{
    return b->pending;
}
