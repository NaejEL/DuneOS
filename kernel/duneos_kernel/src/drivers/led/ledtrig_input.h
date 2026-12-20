#pragma once

/*
 * The input-events trigger of the LED ring (LED-RING-01, ADR 081): the knob and
 * its press light the strip board.yaml declares `ring:` on, with no reader of
 * /dev/input/event0. Compiled in only on such a board (CONFIG_DUNEOS_LEDTRIG_INPUT);
 * elsewhere every hook below is an inline no-op and no symbol exists.
 */

#include "sdkconfig.h"
#include "duneos/input_ioctl.h"
#include "duneos/ledstrip.h"

#include <errno.h>
#include <stdbool.h>
#include <stdint.h>

#ifdef CONFIG_DUNEOS_LEDTRIG_INPUT

void ledtrig_input_init(void);

/* drv_input's hook, called with its ring lock held from task or ISR context for
 * an event the screen policy delivered. Updates state only. True when the caller
 * must start the renderer once the lock is released. */
bool ledtrig_input_event(const input_event_t *ev, uint32_t now_ms, bool validate_press);
/* Starts the renderer; task context only. */
void ledtrig_input_kick(void);
/* The ISR path could not queue the kick: let the next event ask again. */
void ledtrig_input_kick_failed(void);
/* The screen went off: drop what is lit. */
void ledtrig_input_screen_off(void);

/* The strip layer: a writer holds (true) or gave back (false) the node. */
void ledtrig_input_set_suspended(bool suspended);
int  ledtrig_input_set(const duneos_ledstrip_trigger_t *t);
void ledtrig_input_get(duneos_ledstrip_trigger_t *t);

#else

static inline void ledtrig_input_init(void) {}
static inline void ledtrig_input_screen_off(void) {}
static inline void ledtrig_input_set_suspended(bool suspended) { (void)suspended; }
static inline int ledtrig_input_set(const duneos_ledstrip_trigger_t *t)
{
    return t->mode == LEDSTRIP_TRIG_INPUT ? -ENOTSUP : 0;
}
static inline void ledtrig_input_get(duneos_ledstrip_trigger_t *t)
{
    t->mode = LEDSTRIP_TRIG_NONE;
    t->level = 0;
    t->r = t->g = t->b = 0;
    t->reserved[0] = t->reserved[1] = t->reserved[2] = 0;
    t->frames = 0;
}

#endif
