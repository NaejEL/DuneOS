/* multi_heap.h, the interface the kernel's app pools and its arena are written on, over dheap. No lock: callers do. */
#include "multi_heap.h"

#include <string.h>

#include "duneos/dheap.h"
#include "duneos/dheap_report.h"

static dheap_t *heap(multi_heap_handle_t h) { return (dheap_t *)h; }

multi_heap_handle_t multi_heap_register(void *start, size_t size) { return (multi_heap_handle_t)dheap_init(start, size, 0); }

void *multi_heap_malloc(multi_heap_handle_t h, size_t size) { return h ? dheap_alloc(heap(h), size, 1) : NULL; }

void *multi_heap_aligned_alloc(multi_heap_handle_t h, size_t size, size_t align)
{
    return h && align && !(align & (align - 1u)) ? dheap_alloc(heap(h), size, align) : NULL;
}

void multi_heap_free(multi_heap_handle_t h, void *p)
{
    if (!h || !p) return;
    dheap_error_t bad = dheap_free(heap(h), p);
    if (bad) dheap_refused("free", p, bad);
}

void *multi_heap_realloc(multi_heap_handle_t h, void *p, size_t size)
{
    if (!p) return multi_heap_malloc(h, size);
    if (!size) {
        multi_heap_free(h, p);
        return NULL;
    }
    dheap_error_t bad = dheap_inspect(heap(h), p);
    if (bad) {
        dheap_refused("realloc", p, bad);
        return NULL;
    }
    if (dheap_resize(heap(h), p, size)) return p;
    void *q = dheap_alloc(heap(h), size, 1);
    if (!q) return NULL;
    size_t had = dheap_block_size(p);
    memcpy(q, p, had < size ? had : size);
    dheap_free(heap(h), p);
    return q;
}

size_t multi_heap_get_allocated_size(multi_heap_handle_t h, void *p)
{
    (void)h;
    return p ? dheap_block_size(p) : 0;
}

size_t multi_heap_free_size(multi_heap_handle_t h) { return h ? dheap_free_bytes(heap(h)) : 0; }

bool multi_heap_check(multi_heap_handle_t h, bool print_errors)
{
    (void)print_errors;
    return dheap_check(heap(h));
}

/* The number of blocks is not kept: no caller asks. */
void multi_heap_get_info(multi_heap_handle_t h, multi_heap_info_t *out)
{
    memset(out, 0, sizeof(*out));
    if (!h) return;
    out->total_free_bytes = dheap_free_bytes(heap(h));
    out->total_allocated_bytes = dheap_capacity(heap(h)) - out->total_free_bytes;
    out->largest_free_block = dheap_largest(heap(h));
    out->minimum_free_bytes = dheap_min_free(heap(h));
}
