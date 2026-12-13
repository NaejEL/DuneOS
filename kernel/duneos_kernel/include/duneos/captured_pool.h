#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/*
 * The captured run's pool (TLSF-02, ADR 008 Pillar 3, ADR 016): one fixed pool
 * carved from the app arena at boot, lent to the host slot for the length of a
 * run. The slot's allocation lookup then serves the captured app from it with
 * the same classification a spawned app's pool gets.
 *
 * Pure: no ESP-IDF, no FreeRTOS, so tests/host/test_captured_pool.c compiles
 * the shipped source. `handle` is the allocator's opaque handle.
 */

typedef struct {
    void    *handle;
    uint8_t *buf;
    size_t   size;
    size_t   free_empty;
} duneos_heap_binding_t;

typedef struct {
    duneos_heap_binding_t pool;
    duneos_heap_binding_t saved;
    void                 *holder;   /* the slot lent the pool */
    bool                  lent;
} duneos_cappool_t;

typedef enum {
    DUNEOS_CAPPOOL_NONE,
    DUNEOS_CAPPOOL_ARENA,     /* carved from the app arena (no-PSRAM boards) */
    DUNEOS_CAPPOOL_EXTERNAL,  /* PSRAM, OSAL_MEM_EXTERNAL (TLSF-03) */
} duneos_cappool_source_t;

/* Where the pool comes from. PSRAM boards have no arena and take the pool from
 * external memory; the others need an arena of at least four times the request. */
duneos_cappool_source_t duneos_cappool_source(bool psram, size_t arena_size, size_t want);

/* -ENOMEM: no pool was carved, the run stays on the kernel heap.
 * -EBUSY: already lent. On success `slot` is the pool and its previous
 * binding is kept for leave. */
int duneos_cappool_lend(duneos_cappool_t *c, void *holder, duneos_heap_binding_t *slot);

/* Gives the slot back what it had. False when `holder` has nothing lent. The
 * pool stays lent (-EBUSY to everyone else) until the caller has reset it and
 * called release. */
bool duneos_cappool_take_back(duneos_cappool_t *c, const void *holder,
                              duneos_heap_binding_t *slot);

/* The pool is reset and idle: it can be lent again. */
void duneos_cappool_release(duneos_cappool_t *c);
