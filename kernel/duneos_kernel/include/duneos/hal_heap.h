#pragma once

/*
 * Heap region seam of the calibration build (DUNEOS_NET_RAM_PROBE): the regions the
 * allocator manages, each with its size, free bytes, largest free block and capability mask.
 * Compiled only in that build; a shipped image has neither this seam nor its caller.
 */

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    uintptr_t start;
    size_t    size;
    size_t    free;
    size_t    largest;
    uint32_t  caps;
} hal_heap_region_t;

/* Fill out[0..max) and return how many regions were written (0 when unsupported), or max + 1
 * when the allocator has more regions than fit. Does not allocate: it runs inside the
 * allocator's walk. */
size_t hal_heap_regions(hal_heap_region_t *out, size_t max);

/* One live block of the traced heap: its size and the call site that allocated it, with that
 * site's own caller (0 when the trace holds one frame). */
typedef struct {
    uintptr_t caller;
    uintptr_t parent;
    size_t    size;
} hal_heap_live_t;

/* Starts the allocator's tracing of live blocks (DUNEOS_NET_RAM_PROBE only: it reserves the
 * record buffer in .bss). 0 or -errno. */
int hal_heap_trace_start(void);

/* Calls `fn` for each block the trace holds live. The trace is paused while it runs and resumed
 * after; `fn` must not allocate. Returns 1 when the record buffer overflowed (the list is then short), else 0. */
size_t hal_heap_trace_each(void (*fn)(void *ctx, const hal_heap_live_t *blk), void *ctx);

/* The largest single allocation the allocator served since the last call, 0 when unsupported.
 * Resets the figure. Bring-up probe only (netmem.c under NETMEM_BRINGUP_PROBE). */
size_t hal_heap_largest_alloc_take(void);

#ifdef __cplusplus
}
#endif
