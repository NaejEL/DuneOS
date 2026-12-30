#pragma once

/*
 * The memory of a chip as a set of heaps: what each piece can do, in which order the pieces are used, a lock each.
 * dheap_plan() turns the chip's table and the reservations into pieces; nothing here knows an address.
 */

#include "duneos/dheap.h"

#ifdef __cplusplus
extern "C" {
#endif

#define DHEAP_LEVELS      3u           /* a request is served by the pieces of its first level, then the next */
#ifndef DHEAP_REGIONS_MAX
#define DHEAP_REGIONS_MAX 8u           /* the most a chip has, its PSRAM and what is set aside for DMA: 6 */
#endif

/* What a piece of memory can do. The numbers are those of ESP-IDF's MALLOC_CAP_*, whose callers pass them; the
 * component that answers it checks that they are equal. */
#define DHEAP_EXEC       (1u << 0)     /* code runs from it */
#define DHEAP_32BIT      (1u << 1)
#define DHEAP_8BIT       (1u << 2)
#define DHEAP_DMA        (1u << 3)
#define DHEAP_SPIRAM     (1u << 10)
#define DHEAP_INTERNAL   (1u << 11)
#define DHEAP_DEFAULT    (1u << 12)    /* a plain malloc() may have it */
#define DHEAP_RETENTION  (1u << 14)
#define DHEAP_RTCRAM     (1u << 15)
#define DHEAP_SPM        (1u << 16)
#define DHEAP_SIMD       (1u << 20)

typedef struct {
    uint32_t level[DHEAP_LEVELS];
} dheap_caps_t;

/* A row of a chip's table, in the order of use. */
typedef struct {
    uintptr_t    start, end;
    dheap_caps_t caps;
    bool         late;                 /* the start-up stacks are on it: free once the scheduler runs */
} dheap_span_t;

typedef struct {
    uintptr_t start, end;
} dheap_hole_t;

typedef struct {
    uintptr_t    start, end;
    uintptr_t    late_end;             /* > end: joined up to there by dheap_regions_late(); start == end: all of it is late */
    dheap_caps_t caps;
} dheap_piece_t;

/* The spans without the holes. Pieces that touch and have the same capabilities are one, a late one becomes the
 * late end of the one before it. `holes` is sorted in place. The number of pieces, or `max` + 1 when there are more. */
unsigned dheap_plan(const dheap_span_t *spans, unsigned nspans, dheap_hole_t *holes, unsigned nholes,
                    dheap_piece_t *out, unsigned max);

/* The piece added last is used first within a level. It may lie inside a block of another one: a pointer belongs to
 * the piece added last. False when there is no room or the memory is too small. */
bool dheap_regions_add(const dheap_piece_t *piece);
/* Called once, by a task, when no core is on its start-up stack any more. */
void dheap_regions_late(void);

/* The requests: any set of DHEAP_*; a piece serves when it can do all of them. No call from an interrupt. */
void *dheap_regions_alloc(size_t size, size_t align, uint32_t caps);
/* DHEAP_NOT_A_BLOCK for memory of no piece. */
dheap_error_t dheap_regions_free(void *p);
/* In place when it can, otherwise a new block and a copy made with interrupts on. `p` is untouched when it returns NULL. */
void *dheap_regions_realloc(void *p, size_t size, size_t align, uint32_t caps, dheap_error_t *bad);
dheap_error_t dheap_regions_inspect(const void *p);

typedef struct {
    size_t total;                      /* free and used */
    size_t free;
    size_t min_free;                   /* sum of the lowest of each piece */
    size_t largest;
} dheap_info_t;

void dheap_regions_info(uint32_t caps, dheap_info_t *out);

/* Piece `i` with the lock held for the length of `look`; false past the last one. */
bool dheap_regions_look(unsigned i, void (*look)(const dheap_t *h, uintptr_t start, uintptr_t end, uint32_t caps, void *arg),
                        void *arg);

#ifdef DHEAP_TESTS
void dheap_regions_reset(void);
#endif

#ifdef __cplusplus
}
#endif
