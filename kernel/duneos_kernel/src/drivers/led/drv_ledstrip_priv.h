#pragma once

/* What the input trigger asks of the strip node (ledtrig_input.c -> drv_ledstrip.c). */

#include <stdint.h>

/* Sends one frame of the ring's pixels (R,G,B, after the board limits). Claims the
 * RMT channel when the trigger holds none. `render_us` is what drawing it took, kept for
 * LEDSTRIP_GET_FRAME. 0, -EBUSY while an app holds the node, or the claim's -errno. */
int ledstrip_trig_frame(unsigned id, const uint8_t *rgb, uint32_t render_us);

/* Gives back the channel the trigger holds; a no-op when it holds none. */
void ledstrip_trig_release(unsigned id);
