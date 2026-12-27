#pragma once

/*
 * The bookkeeping of a cyclic DMA ring of audio buffers (hal_i2s.c). Pure C: which buffer the DMA
 * finished, which one the task may touch, and until when. The DMA never stops at a late task, so a
 * buffer the task holds has a deadline: the turn on which the DMA is done with it again.
 *
 * `ends` counts buffers finished since the start and wraps. The caller holds a lock around every call.
 */

#include <stdbool.h>
#include <stdint.h>

typedef struct {
    uint8_t  n;         /* buffers in the ring, at least 2 */
    uint8_t  last;      /* the one the DMA finished last */
    uint8_t  ready;     /* finished ones the task has not taken, oldest first; n - 1 at most */
    uint32_t ends;
    uint32_t late;      /* buffers the DMA took again before the task did */
} ll_pcm_ring_t;

typedef struct {
    uint8_t  index;
    uint32_t deadline;  /* `ends` once the DMA has been through it again */
} ll_pcm_slot_t;

/* The DMA starts at buffer 0. A player may fill the others at once; a recorder has none yet. */
static inline void ll_pcm_ring_start(ll_pcm_ring_t *r, uint8_t n, bool play)
{
    *r = (ll_pcm_ring_t){ .n = n, .last = (uint8_t)(n - 1u), .ready = play ? (uint8_t)(n - 1u) : 0u };
}

/* The DMA finished buffers up to `index`: returns how many, the first of them being *first. More than
 * one when the interrupt was held off; a whole turn or more cannot be told from the rest of it. */
static inline uint8_t ll_pcm_ring_ended(ll_pcm_ring_t *r, uint8_t index, uint8_t *first)
{
    uint8_t count = (uint8_t)((index + r->n - r->last - 1u) % r->n + 1u);
    *first = (uint8_t)((r->last + 1u) % r->n);
    r->last = index;
    r->ends += count;
    uint32_t ready = (uint32_t)r->ready + count, most = r->n - 1u;
    if (ready > most) {
        r->late += ready - most;
        ready = most;
    }
    r->ready = (uint8_t)ready;
    return count;
}

static inline bool ll_pcm_ring_take(ll_pcm_ring_t *r, ll_pcm_slot_t *slot)
{
    if (r->ready == 0)
        return false;
    slot->index = (uint8_t)((r->last + r->n - r->ready + 1u) % r->n);
    uint32_t ahead = (slot->index + r->n - r->last) % r->n;
    slot->deadline = r->ends + (ahead ? ahead : r->n);
    r->ready--;
    return true;
}

static inline bool ll_pcm_ring_passed(const ll_pcm_ring_t *r, uint32_t deadline)
{
    return (int32_t)(r->ends - deadline) >= 0;
}

/* The task still has the buffer to itself: the DMA is not in it yet. */
static inline bool ll_pcm_ring_holds(const ll_pcm_ring_t *r, const ll_pcm_slot_t *slot)
{
    return !ll_pcm_ring_passed(r, slot->deadline - 1u);
}
