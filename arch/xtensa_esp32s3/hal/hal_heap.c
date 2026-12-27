/*
 * Heap regions for the calibration build: one row per region, from the heap's own walk, with what the same blocks
 * would cost under ESP-IDF 6.1.1's allocator, which this heap replaced. The walk holds the region's lock, so the
 * callback only adds up numbers.
 */
#include "duneos/hal_heap.h"

#include "esp_heap_caps.h"

#include "duneos/dheap_regions.h"

/* components/heap/tlsf/tlsf.c, control_construct(): 8, 16 or 32 classes per doubling by the size of the region. */
static uint32_t idf_classes_log2(size_t region)
{
    return region <= 16u * 1024u ? 3u : region <= 256u * 1024u ? 4u : 5u;
}

static size_t idf_table(size_t region)
{
    const size_t control = 36u, heap = 20u;             /* sizeof(control_t), sizeof(heap_t) */
    uint32_t classes = idf_classes_log2(region);
    size_t rows = (32u - (uint32_t)__builtin_clz((unsigned)region)) - (classes + 2u) + 1u;
    return heap + control + rows * 4u + rows * (4u << classes);
}

/* mapping_search() rounds a size up to its class, and the block is cut there. */
static size_t idf_block(size_t size, size_t region)
{
    uint32_t classes = idf_classes_log2(region);
    if (size < (4u << classes)) return size;
    size_t step = (size_t)1 << (31u - (uint32_t)__builtin_clz((unsigned)size) - classes);
    return (size + step - 1u) & ~(step - 1u);
}

static bool on_block(void *p, size_t size, bool used, void *arg)
{
    (void)p;
    hal_heap_region_t *r = arg;
    if (used) r->idf_rounding += idf_block(size, r->size) - size;
    return true;
}

static void look(const dheap_t *h, uintptr_t start, uintptr_t end, uint32_t caps, void *arg)
{
    hal_heap_region_t *r = arg;
    *r = (hal_heap_region_t){ .start = start, .size = end - start, .free = dheap_free_bytes(h),
                              .largest = dheap_largest(h), .caps = caps, .table = dheap_table_bytes(h),
                              .idf_table = idf_table(end - start) };
    dheap_walk(h, on_block, r);
}

/* The heap's hook (CONFIG_HEAP_USE_HOOKS, set by the probe overlay only): it runs inside
 * every allocation, so it only keeps a maximum. */
static volatile size_t s_largest_alloc;

void esp_heap_trace_alloc_hook(void *ptr, size_t size, uint32_t caps)
{
    (void)ptr;
    if ((caps & MALLOC_CAP_SPIRAM) == 0 && size > s_largest_alloc) s_largest_alloc = size;
}

size_t hal_heap_largest_alloc_take(void)
{
    size_t v = s_largest_alloc;
    s_largest_alloc = 0;
    return v;
}

size_t hal_heap_regions(hal_heap_region_t *out, size_t max)
{
    size_t n = 0;
    hal_heap_region_t r;
    while (dheap_regions_look((unsigned)n, look, &r)) {
        if (n == max) return max + 1;
        out[n++] = r;
    }
    return n;
}
