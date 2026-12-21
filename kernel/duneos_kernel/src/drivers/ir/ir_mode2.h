#pragma once

/*
 * Captured level runs -> LIRC mode2 samples, into a caller-owned ring.
 *
 * Pure C, no ESP-IDF or FreeRTOS: drv_ir.c feeds it from the RMT ISR and drains
 * it from read(), under its own lock; tests/host/test_ir_mode2.c runs it on the
 * host. Nothing here locks.
 *
 * One ring slot is held back so that an overrun can always be reported: when
 * only that slot is left, it takes a LIRC_MODE2_OVERFLOW sample and the rest of
 * the frame is dropped, so unread samples are never overwritten.
 */

/* The infrared node's ring (drv_ir.c) and the point at which a hardware chunk
 * wakes its reader mid-frame: a raw capture of 1024 runs passes through a
 * ring a quarter of its size because the reader drains at every wake. The
 * overflow-ends-frame guard stays on, so noise that fills the ring is still
 * cut at the next frame end. */
#define IR_MODE2_RING_WORDS 256
#define IR_MODE2_WAKE_WORDS 128

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct {
    uint32_t *buf;
    size_t    cap;
    size_t    head;
    size_t    tail;
    size_t    count;
    bool      active_low;
    bool      pending;
    bool      dropping;
    uint32_t  pend;
    bool      resume;
    bool      woken;
} ir_mode2_t;

void   ir_mode2_init(ir_mode2_t *m, uint32_t *buf, size_t cap, bool active_low);

/* level: the raw pin level. A zero duration is ignored. A run of the same
 * type as the one before it extends that sample, saturating at
 * LIRC_VALUE_MASK. */
void   ir_mode2_feed(ir_mode2_t *m, int level, uint32_t duration_us);

/* Ends the frame: flushes the last sample, then one LIRC_MODE2_TIMEOUT sample
 * carrying timeout_us. A frame that fed nothing emits nothing. */
void   ir_mode2_end(ir_mode2_t *m, uint32_t timeout_us);

/* Streaming policy for a line that may never idle (the sub-GHz capture, whose
 * slicer output is noise without a carrier): an overflow still queues one
 * LIRC_MODE2_OVERFLOW marker and drops what follows, but the drop ends by
 * itself once the reader has drained the ring to half, instead of at the next
 * frame end. The default (off) is the infrared node's policy, unchanged. */
void   ir_mode2_set_resume(ir_mode2_t *m, bool on);

/* True once, when the ring holds at least `threshold` words since the reader
 * last drained it below that level: the mid-frame "data available" event.
 * threshold 0 never fires. */
bool   ir_mode2_wake_due(ir_mode2_t *m, size_t threshold);

size_t ir_mode2_count(const ir_mode2_t *m);
size_t ir_mode2_pop(ir_mode2_t *m, uint32_t *out, size_t max);
