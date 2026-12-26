#include "btn_click.h"

btn_click_kind_t btn_click_step(btn_click_t *c, bool down, uint32_t now_ms, uint32_t long_ms, uint32_t double_ms)
{
    uint32_t held = now_ms - c->since_ms;
    bool pressed = down && !c->down, released = !down && c->down;
    c->down = down;

    if (pressed) {
        bool second = c->waiting && held < double_ms;
        bool late = c->waiting && !second;
        c->waiting = false;
        c->told = second;
        c->since_ms = now_ms;
        return second ? BTN_CLICK_DOUBLE : late ? BTN_CLICK_SHORT : BTN_CLICK_NONE;
    }
    if (down && !c->told && held >= long_ms) {
        c->told = true;
        return BTN_CLICK_LONG;
    }
    if (released && !c->told) c->waiting = true;
    if (c->waiting && held >= double_ms) {
        c->waiting = false;
        return BTN_CLICK_SHORT;
    }
    return BTN_CLICK_NONE;
}
