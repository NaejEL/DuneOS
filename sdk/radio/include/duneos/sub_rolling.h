#pragma once

/*
 * sub_rolling — recognises a rolling-code (KeeLoq-shaped) frame in a RAW
 * capture, so the Sub-GHz tools can refuse to transmit it. Pure C.
 *
 * Recognition only: nothing here decodes, decrypts or reproduces a code. A
 * KeeLoq frame is a preamble of short equal pulses and spaces, a header gap of
 * about ten of those, then 66 pulse-width-modulated bits. Replaying such a
 * capture desynchronises the owner's own remote, and rolling codes are out of
 * scope for this project.
 */

#include <stddef.h>
#include <stdint.h>

/* True when the signed-microsecond samples (positive = carrier on) hold at
 * least one frame of that shape. */
int sub_is_rolling_code(const int32_t *samples, size_t n);
