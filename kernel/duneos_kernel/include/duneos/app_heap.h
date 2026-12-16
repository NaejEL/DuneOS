#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/*
 * Which heap an app's allocation call belongs to (TLSF-01, ADR 008 Pillar 3).
 *
 * Pure: no ESP-IDF, no FreeRTOS, so tests/host/test_app_heap.c compiles the
 * shipped source. supervisor.c reads the slot under its pool lock, asks these
 * functions, and acts on the answer while still holding it.
 */

typedef struct {
    uintptr_t base;
    size_t    size;
} duneos_mem_range_t;

typedef enum {
    DUNEOS_PTR_NOOP,     /* NULL: nothing to do */
    DUNEOS_PTR_POOL,     /* in the caller's live pool */
    DUNEOS_PTR_ORPHAN,   /* app memory with no live pool to return it to */
    DUNEOS_PTR_GENERAL,  /* the kernel heap */
} duneos_ptr_class_t;

/*
 * `pool` is the caller's own pool, as its owner recorded it: when the owner
 * is gone the range still names memory that was the app's. Anything in the
 * pool or in the app `arena` that is not a live pool block is ORPHAN, and an
 * ORPHAN pointer must never reach heap_caps_free/realloc: the arena is itself
 * one block of the kernel heap.
 */
duneos_ptr_class_t duneos_app_heap_classify(const void *p, duneos_mem_range_t pool,
                                            bool pool_live, duneos_mem_range_t arena);

/*
 * TLSF-03: as above, plus `captured`, the captured run's pool. It lives in the
 * arena on a board that has one, but on a PSRAM board it is a block of the
 * kernel heap on its own: a pointer in it that is not a live pool block is an
 * ORPHAN there too, never GENERAL. {0, 0} when no pool was carved.
 */
duneos_ptr_class_t duneos_app_heap_classify_cap(const void *p, duneos_mem_range_t pool,
                                                bool pool_live, duneos_mem_range_t arena,
                                                duneos_mem_range_t captured);

typedef enum {
    DUNEOS_OWNER_NONE,  /* not an app's task: the kernel heap */
    DUNEOS_OWNER_LIVE,
    DUNEOS_OWNER_GONE,  /* the app this task belongs to has been unloaded */
} duneos_owner_state_t;

/*
 * `owner_gen`/`owner_pooled` are what the task recorded when it was created;
 * `slot_*` is the slot as it is now. A slot relaunched since carries another
 * generation, and a pooled owner whose slot no longer has a pool is gone even
 * before the relaunch moves the generation.
 */
duneos_owner_state_t duneos_app_owner_resolve(bool has_owner, uint32_t owner_gen,
                                              bool owner_pooled, bool slot_active,
                                              uint32_t slot_gen, bool slot_has_pool);

typedef enum {
    DUNEOS_ALLOC_POOL,
    DUNEOS_ALLOC_GENERAL,
    DUNEOS_ALLOC_REFUSE,  /* NULL with ENOMEM; the kernel heap is not touched */
} duneos_alloc_route_t;

duneos_alloc_route_t duneos_app_alloc_route(duneos_owner_state_t owner, bool slot_has_pool);

/*
 * MEM-01 D4: an app that declared a heap never runs without one. `min_size` is
 * the allocator's smallest registrable pool; a smaller declaration was never
 * pooled and still is not. 0, or -ENOMEM when a pool was due and no source
 * could give a block.
 */
int duneos_launch_heap_check(size_t declared, size_t min_size, bool have_block);

/*
 * HEAP-PSRAM-01: where a per-app heap pool is asked first. On a PSRAM board a
 * pool above DUNEOS_POOL_EXTERNAL_MIN goes to external RAM, whose largest block
 * is megabytes, instead of an internal heap whose largest block is ~31 KiB
 * once WiFi and the display are up (ADR 008 Pillar 4). Smaller pools, and every
 * pool on a board without PSRAM, take the app-arena path. Either way the caller
 * falls back to the arena path when the first source cannot serve.
 */
#define DUNEOS_POOL_EXTERNAL_MIN 8192u

typedef enum {
    DUNEOS_POOL_ARENA_FIRST,
    DUNEOS_POOL_EXTERNAL_FIRST,
} duneos_pool_route_t;

duneos_pool_route_t duneos_heap_pool_route(bool psram_board, size_t size);
