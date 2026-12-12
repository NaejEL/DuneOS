#pragma once

/*
 * tvbgone_model — the pure half of the TV-B-Gone app: the built-in table of
 * consumer power-toggle codes and the sweep cursor. No fd, no gfx, no libdune,
 * no ESP-IDF — C17 + libc only, so tests/host compiles it with the host CC
 * (test_tvbgone). Side-loaded app; the hardware power-off is AC8, verified on
 * the T-Embed and never in CI.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "duneos/ir_decode.h"   /* ir_frame_t, ir_proto_t — header only */

typedef struct {
    const char *label;   /* short brand/device name for the progress line */
    ir_frame_t  frame;   /* a parsed NEC/RC5/SIRC power-toggle frame       */
} tvbgone_code_t;

/* The built-in, curated set of consumer power-toggle codes. Parsed protocols
 * only (NEC/RC5/SIRC), no raw waveforms: every entry encodes with ir_encode()
 * and round-trips through ir_decode(), both proved by test_tvbgone (AC4/AC5). */
extern const tvbgone_code_t TVBGONE_CODES[];
extern const size_t         TVBGONE_CODE_COUNT;

/* The carrier and duty a parsed protocol is transmitted at, matching
 * sdk/ir/ir_file.c's proto_carrier: RC5 is 36 kHz, the rest 38 kHz; 33 % duty. */
uint32_t tvbgone_carrier_hz(ir_proto_t proto);
uint32_t tvbgone_duty_pct(ir_proto_t proto);

/*
 * The sweep cursor: visits every table entry exactly once, in order, then
 * reports completion. It owns no I/O; the app drives it one code at a time,
 * calling tvbgone_sweep_advance() only after a code was sent. An abort (BACK)
 * simply stops advancing, so the cursor stays where it was; a new sweep is a
 * fresh tvbgone_sweep_init(), which restarts from 0.
 */
typedef struct {
    int next;    /* index of the entry to send next, 0..count */
    int count;
} tvbgone_sweep_t;

void tvbgone_sweep_init(tvbgone_sweep_t *s, int count);

/* The entry about to be sent, or -1 when the sweep is complete. */
int tvbgone_sweep_current(const tvbgone_sweep_t *s);

/* True once every entry has been sent. */
bool tvbgone_sweep_done(const tvbgone_sweep_t *s);

/* Step to the next entry after the current one was sent. No-op when done. */
void tvbgone_sweep_advance(tvbgone_sweep_t *s);

/* How many entries have been sent so far, 0..count. */
int tvbgone_sweep_sent(const tvbgone_sweep_t *s);
