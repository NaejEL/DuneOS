#pragma once

/*
 * Heap region seam of the calibration build (DUNEOS_NET_RAM_PROBE): the regions the
 * allocator manages, each with its size, free bytes, largest free block and capability mask,
 * and what ESP-IDF's allocator would have cost for the same blocks.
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
    size_t    table;         /* what the region's heap keeps for itself */
    size_t    idf_table;     /* the same under ESP-IDF's allocator, */
    size_t    idf_rounding;  /* and what it would have added to the blocks in use */
} hal_heap_region_t;

/* Fill out[0..max) and return how many regions were written (0 when unsupported), or max + 1
 * when the allocator has more regions than fit. Does not allocate: it runs inside the
 * allocator's walk. */
size_t hal_heap_regions(hal_heap_region_t *out, size_t max);

/* The largest single allocation the allocator served since the last call, 0 when unsupported.
 * Resets the figure. Bring-up probe only (netmem.c under NETMEM_BRINGUP_PROBE). */
size_t hal_heap_largest_alloc_take(void);

#ifdef __cplusplus
}
#endif
