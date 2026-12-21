#pragma once

/* What the remote adds to the LED unit's input; the only place the two meet. */

#include "bala_led.h"
#include "bala_remote.h"

#define BALA_LED_REMOTE_LOST_MS 2000

static inline void bala_led_in_remote(bala_led_in_t *in, const bala_remote_t *r, uint32_t now_ms)
{
    if (r->state == BALA_REMOTE_DRIVE) {
        in->remote = BALA_LED_REMOTE_DRIVER;
        in->ref_speed = r->st.speed;
        in->ref_turn = r->st.turn;
    } else if (r->state == BALA_REMOTE_LISTEN) {
        bool lost = r->lost_ms != 0 && (int32_t)(now_ms - r->lost_ms) < BALA_LED_REMOTE_LOST_MS;
        in->remote = lost ? BALA_LED_REMOTE_LOST : BALA_LED_REMOTE_LISTENING;
    } else {
        in->remote = BALA_LED_REMOTE_NONE;
    }
}
