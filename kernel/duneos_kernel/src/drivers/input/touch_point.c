#include "touch_point.h"

#define FT6X36_MAX_FINGERS  2

touch_point_t ft6x36_parse(const uint8_t r[5])
{
    uint8_t fingers = r[0] & 0x0F;
    return (touch_point_t){
        .down = fingers >= 1 && fingers <= FT6X36_MAX_FINGERS,
        .x    = (uint16_t)((r[1] & 0x0F) << 8 | r[2]),
        .y    = (uint16_t)((r[3] & 0x0F) << 8 | r[4]),
    };
}

touch_point_t cst3530_parse(const uint8_t r[CST3530_REPORT_BYTES])
{
    return (touch_point_t){
        .down = (r[3] & 0x0F) != 0 && (r[8] & 0xF0) != 0,
        .x    = (uint16_t)((r[7] & 0x0F) << 8 | r[4]),
        .y    = (uint16_t)((r[7] & 0xF0) << 4 | r[5]),
    };
}

touch_point_t touch_to_screen(touch_point_t p, uint16_t w, uint16_t h, unsigned turns)
{
    /* The controller's own width and height. */
    uint16_t cw = (turns & 1u) ? h : w, ch = (turns & 1u) ? w : h;
    uint16_t x = p.x < cw ? p.x : (uint16_t)(cw - 1);
    uint16_t y = p.y < ch ? p.y : (uint16_t)(ch - 1);

    switch (turns & 3u) {
    case 0: p.x = x;                     p.y = y;                     break;
    case 1: p.x = y;                     p.y = (uint16_t)(cw - 1 - x); break;
    case 2: p.x = (uint16_t)(cw - 1 - x); p.y = (uint16_t)(ch - 1 - y); break;
    case 3: p.x = (uint16_t)(ch - 1 - y); p.y = x;                     break;
    }
    return p;
}

bool touch_coalesce(input_event_t *ring, int size, int head, int tail, const input_event_t *ev)
{
    if (ev->type != INPUT_EV_ABS) return false;
    input_event_t *last = 0;
    while (head != tail) {
        head = (head + size - 1) % size;
        if (ring[head].type != INPUT_EV_ABS) return false;
        if (ring[head].code != ev->code) continue;
        if (last) {
            *last = *ev;
            return true;
        }
        last = &ring[head];
    }
    return false;
}
