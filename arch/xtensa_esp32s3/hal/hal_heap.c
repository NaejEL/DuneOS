/*
 * Heap regions for the calibration build: one row per heap the ESP-IDF allocator manages, from
 * its own walk. The walk holds the allocator's lock, so the callback only adds up numbers into
 * the caller's array.
 */
#include "duneos/hal_heap.h"

#include <errno.h>

#include "esp_heap_caps.h"
#include "esp_heap_trace.h"
#include "heap_memory_layout.h"

typedef struct {
    hal_heap_region_t *out;
    size_t             max;
    size_t             n;
    bool               more;
} walk_t;

static uint32_t caps_of(intptr_t start)
{
    for (size_t i = 0; i < soc_memory_region_count; i++) {
        const soc_memory_region_t *r = &soc_memory_regions[i];
        if (start >= r->start && (size_t)(start - r->start) < r->size)
        {
            uint32_t caps = 0;
            for (size_t p = 0; p < sizeof(soc_memory_types[0].caps) / sizeof(soc_memory_types[0].caps[0]); p++)
                caps |= soc_memory_types[r->type].caps[p];
            return caps;
        }
    }
    return 0;
}

static bool on_block(walker_heap_into_t heap, walker_block_info_t block, void *user)
{
    walk_t *w = user;
    hal_heap_region_t *r = NULL;
    for (size_t i = 0; i < w->n; i++)
        if (w->out[i].start == (uintptr_t)heap.start) r = &w->out[i];
    if (!r) {
        if (w->n == w->max) {
            w->more = true;
            return false;
        }
        r = &w->out[w->n++];
        r->start = (uintptr_t)heap.start;
        r->size = (size_t)(heap.end - heap.start);
        r->free = r->largest = 0;
        r->caps = caps_of(heap.start);
    }
    if (!block.used) {
        r->free += block.size;
        if (block.size > r->largest) r->largest = block.size;
    }
    return true;
}

/* The allocator's own hook (CONFIG_HEAP_USE_HOOKS, set by the probe overlay only): it runs inside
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
    walk_t w = { .out = out, .max = max, .n = 0, .more = false };
    heap_caps_walk_all(on_block, &w);
    return w.more ? max + 1 : w.n;
}

#define TRACE_RECORDS 300
static heap_trace_record_t s_trace[TRACE_RECORDS];

int hal_heap_trace_start(void)
{
    if (heap_trace_init_standalone(s_trace, TRACE_RECORDS) != ESP_OK) return -EIO;
    return heap_trace_start(HEAP_TRACE_LEAKS) == ESP_OK ? 0 : -EIO;
}

size_t hal_heap_trace_each(void (*fn)(void *ctx, const hal_heap_live_t *blk), void *ctx)
{
    if (heap_trace_stop() != ESP_OK) return 0;
    heap_trace_summary_t sum;
    size_t overflowed = heap_trace_summary(&sum) == ESP_OK && sum.has_overflowed;
    size_t n = heap_trace_get_count();
    for (size_t i = 0; i < n; i++) {
        heap_trace_record_t rec;
        if (heap_trace_get(i, &rec) != ESP_OK) continue;
        hal_heap_live_t blk = { .caller = (uintptr_t)rec.alloced_by[0],
                                .parent = CONFIG_HEAP_TRACING_STACK_DEPTH > 1
                                              ? (uintptr_t)rec.alloced_by[1] : 0,
                                .size = rec.size };
        fn(ctx, &blk);
    }
    (void)heap_trace_resume();
    return overflowed;
}
