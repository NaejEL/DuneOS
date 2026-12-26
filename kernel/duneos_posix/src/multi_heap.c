/*
 * multi_heap.h over TLSF, constant time and little fragmentation. Its tables take 3 KB per heap, which an
 * app's pool of a few KB cannot pay: a pool under TLSF_MIN_BYTES is a list_heap.c instead.
 */
#include "multi_heap.h"

#include <stdint.h>

#include "list_heap.h"
#include "tlsf.h"

#define TLSF_MIN_BYTES (64u * 1024u)
#define ALIGN          8u

struct multi_heap_info {
    list_heap_t *list;      /* NULL: `tlsf` */
    tlsf_t       tlsf;
    size_t       free_bytes;
    size_t       min_free;
};

multi_heap_handle_t multi_heap_register(void *start, size_t size)
{
    uintptr_t at = ((uintptr_t)start + ALIGN - 1u) & ~(uintptr_t)(ALIGN - 1u);
    size_t lost = at - (uintptr_t)start + sizeof(struct multi_heap_info);
    if (!start || size <= lost) return NULL;
    multi_heap_handle_t h = (multi_heap_handle_t)at;
    void *pool = h + 1;
    size -= lost;
    h->list = NULL;
    h->tlsf = NULL;
    if (size < TLSF_MIN_BYTES) {
        h->list = list_heap_register(pool, size);
        return h->list ? h : NULL;
    }
    h->tlsf = tlsf_create_with_pool(pool, size & ~(size_t)(ALIGN - 1u));
    if (!h->tlsf) return NULL;
    multi_heap_info_t info;
    h->free_bytes = h->min_free = 0;
    multi_heap_get_info(h, &info);
    h->free_bytes = h->min_free = info.total_free_bytes;
    return h;
}

/* A block costs its size and the word in front of it. */
static size_t cost(void *p)
{
    return tlsf_block_size(p) + tlsf_alloc_overhead();
}

static void *taken(multi_heap_handle_t h, void *p)
{
    if (!p) return NULL;
    h->free_bytes -= cost(p);
    if (h->free_bytes < h->min_free) h->min_free = h->free_bytes;
    return p;
}

void *multi_heap_malloc(multi_heap_handle_t h, size_t size)
{
    if (!h || !size) return NULL;
    return h->list ? list_heap_malloc(h->list, size) : taken(h, tlsf_malloc(h->tlsf, size));
}

void *multi_heap_aligned_alloc(multi_heap_handle_t h, size_t size, size_t align)
{
    if (!h || !size || (align & (align - 1u))) return NULL;
    return h->list ? list_heap_aligned_alloc(h->list, size, align) : taken(h, tlsf_memalign(h->tlsf, align, size));
}

void multi_heap_free(multi_heap_handle_t h, void *p)
{
    if (!h || !p) return;
    if (h->list) {
        list_heap_free(h->list, p);
        return;
    }
    h->free_bytes += cost(p);
    tlsf_free(h->tlsf, p);
}

void *multi_heap_realloc(multi_heap_handle_t h, void *p, size_t size)
{
    if (!p) return multi_heap_malloc(h, size);
    if (!size) {
        multi_heap_free(h, p);
        return NULL;
    }
    if (h->list) return list_heap_realloc(h->list, p, size);
    size_t before = cost(p);
    void *q = tlsf_realloc(h->tlsf, p, size);
    if (!q) return NULL;
    h->free_bytes += before;
    return taken(h, q);
}

size_t multi_heap_get_allocated_size(multi_heap_handle_t h, void *p)
{
    if (!p) return 0;
    return h->list ? list_heap_block_size(p) : tlsf_block_size(p);
}

size_t multi_heap_free_size(multi_heap_handle_t h)
{
    if (!h) return 0;
    return h->list ? list_heap_free_size(h->list) : h->free_bytes;
}

bool multi_heap_check(multi_heap_handle_t h, bool print_errors)
{
    (void)print_errors;
    if (h->list) return list_heap_check(h->list);
    return tlsf_check(h->tlsf) == 0 && tlsf_check_pool(tlsf_get_pool(h->tlsf)) == 0;
}

static void count(void *p, size_t size, int used, void *user)
{
    (void)p;
    multi_heap_info_t *out = user;
    out->total_blocks++;
    if (used) {
        out->allocated_blocks++;
        out->total_allocated_bytes += size;
        return;
    }
    out->free_blocks++;
    out->total_free_bytes += size;
    if (size > out->largest_free_block) out->largest_free_block = size;
}

void multi_heap_get_info(multi_heap_handle_t h, multi_heap_info_t *out)
{
    *out = (multi_heap_info_t){ 0 };
    if (!h) return;
    if (h->list) {
        list_heap_get_info(h->list, out);
        return;
    }
    tlsf_walk_pool(tlsf_get_pool(h->tlsf), count, out);
    out->minimum_free_bytes = h->min_free;
}
