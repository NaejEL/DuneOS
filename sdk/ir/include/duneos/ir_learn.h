#pragma once

/*
 * Learn: joining the frames of one signal into a raw record.
 *
 * The receiver ends a frame after at most LIRC_DUNEOS_TIMEOUT_MAX_US of silence, so
 * a remote whose frames sit further apart than that (many air-conditioner and Sony
 * remotes) arrives as several frames. When no parser matches the first one, frames
 * that follow within IR_LEARN_JOIN_US of each other are one raw record, the silence
 * between them kept as a space duration. Pure C17, no I/O (SPEC-ir-03 Q6).
 */

#include <stddef.h>
#include <stdint.h>

#define IR_LEARN_JOIN_US 150000u

typedef struct {
    uint32_t *dur;      /* alternating pulse, space, pulse ... in us; always an odd count */
    size_t    cap;
    size_t    n;
} ir_learn_raw_t;

void ir_learn_raw_init(ir_learn_raw_t *r, uint32_t *dur, size_t cap);

/* Appends one frame of mode2 words (a leading space is skipped, a trailing space
 * dropped, so the record stays pulse-first and pulse-last). From the second frame
 * on, `gap_us` goes in first as the space between them. 0 on success; -ENOSPC when
 * the record would pass its capacity (it is then left as it was); -EINVAL when the
 * frame holds no pulse. */
int ir_learn_raw_append(ir_learn_raw_t *r, const uint32_t *words, size_t cnt, uint32_t gap_us);

/* The silence between two frames: the receive timeout the first one ended with,
 * plus the time that went by between the app seeing that end and seeing the next
 * frame's first word (0 when the clock went backwards), capped to what a duration holds. */
uint32_t ir_learn_gap_us(uint32_t timeout_us, uint64_t end_seen_us, uint64_t next_seen_us);
