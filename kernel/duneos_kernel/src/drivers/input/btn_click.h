#pragma once

#include <stdbool.h>
#include <stdint.h>

/* One key that says three things: a short press, a long one, two in a row. Pure, host-tested; times in ms, modulo
 * 2^32. A short press is only known once no second one came, `double_ms` after it began. */

typedef enum { BTN_CLICK_NONE = 0, BTN_CLICK_SHORT, BTN_CLICK_LONG, BTN_CLICK_DOUBLE } btn_click_kind_t;

typedef struct {
    bool     down;
    bool     told;       /* this press has said what it had to */
    bool     waiting;    /* a short press waits for a second one */
    uint32_t since_ms;   /* the last press */
} btn_click_t;

/* Call at every look at the key, pressed or not. */
btn_click_kind_t btn_click_step(btn_click_t *c, bool down, uint32_t now_ms, uint32_t long_ms, uint32_t double_ms);
