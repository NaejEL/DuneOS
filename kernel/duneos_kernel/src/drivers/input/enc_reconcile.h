#pragma once

#include <stdint.h>
#include "enc_decode.h"

/*
 * Re-seating the decoder after the counter was parked (INPUT-ISR-01).
 *
 * Pure C17. While the encoder is parked the counter sees nothing, so whatever
 * the knob did is invisible to it. The A/B levels saved at park and the levels
 * read at resume say where in the Gray cycle the knob now sits relative to a
 * detent rest; the decoder reference is moved so that position is read as the
 * residue past a rest, and the next whole detent in either direction emits
 * exactly once.
 *
 * More than one transition while parked is ambiguous (the direction cannot be
 * recovered from two levels). The residue is then assumed forward; this is
 * harmless only because the screen policy swallows the first detent after a
 * wake. A knob resumed mid-detent can also see its first detent in one direction
 * reported at the next PCNT watch point instead of the one it crossed: the watch
 * points sit on whole detents of the counter, the reference now sits off them.
 */

#define ENC_LEVEL_A  2u
#define ENC_LEVEL_B  1u

/* Position 0..3 in the CW sequence 00 -> 10 -> 11 -> 01. */
uint32_t enc_gray_pos(uint32_t ab);

/* `count_now` is the counter at resume, whatever it holds. */
void enc_reconcile(enc_decode_t *d, uint32_t ab_park, uint32_t ab_resume,
                   int32_t count_now);
