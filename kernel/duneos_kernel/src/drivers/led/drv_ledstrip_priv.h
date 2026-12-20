#pragma once

/* What the input trigger asks of the strip node (ledtrig_input.c -> drv_ledstrip.c). */

#include <stdint.h>

/* Sends one frame of the ring's pixels (R,G,B, after the board limits). Claims the
 * RMT channel when the trigger holds none. 0, -EBUSY while an app holds the node,
 * or the claim's -errno. */
int ledstrip_trig_frame(unsigned id, const uint8_t *rgb);

/* Gives back the channel the trigger holds; a no-op when it holds none. */
void ledstrip_trig_release(unsigned id);
