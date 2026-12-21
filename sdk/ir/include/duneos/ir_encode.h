#pragma once

/*
 * Infrared frame encoders — the inverse of duneos/ir_decode.h.
 *
 * An ir_frame_t becomes a run of LIRC mode2 words (see duneos/lirc_ioctl.h):
 * pulses and spaces in microseconds, tagged in the top byte, ready to hand to
 * write(DUNEOS_IR_DEV, ...). The timing constants match ir_decode.c exactly,
 * so a frame encoded here decodes back to itself through ir_decode().
 *
 * Pure C17 + libc, no kernel or SDK dependency beyond the mode2 tags. Errors
 * follow ADR 001: a word count (> 0) on success, -errno on failure.
 */

#include <stddef.h>
#include <stdint.h>

#include "duneos/ir_decode.h"

/* The longest frame any encoder here emits is Kaseikyo's 99 words (2 header +
 * 96 bit + 1 stop); this gives callers a safe fixed buffer. */
#define IR_ENCODE_MAX_WORDS 128

/* Encodes `frame` into tagged mode2 words in out[0..cap). Returns the number
 * of words written, -EINVAL on a NULL argument, a buffer too small, or a
 * protocol the encoders do not produce (IR_PROTO_UNKNOWN and any value out of
 * range). Address and command are masked to the protocol's widths. A frame with repeat set and proto NEC
 * emits the NEC repeat burst. */
int ir_encode(const ir_frame_t *frame, uint32_t *out, size_t cap);

/* Turns a Flipper `data:` list — alternating durations in microseconds, the
 * first a pulse — into tagged mode2 words (even index PULSE, odd SPACE).
 * Returns the number of words written (= n), -EINVAL on a NULL argument, an
 * empty list, or a buffer too small. */
int ir_encode_raw(const uint32_t *durations_us, size_t n,
                  uint32_t *out, size_t cap);
