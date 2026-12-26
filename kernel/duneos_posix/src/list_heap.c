/*
 * The heap of a small pool: boundary tags, a list of the free blocks, first fit, neighbours merged on
 * every free. The heap's own record sits at the start of the memory it is given.
 */
#include "list_heap.h"

#include <stdint.h>
#include <string.h>

#define ALIGN     8u
#define HDR       sizeof(tag_t)
#define USED      1u
#define MIN_BODY  sizeof(link_t)

/* In front of every block; `size` counts the body only and is a multiple of 8, bit 0 = used. */
typedef struct {
    uint32_t prev;    /* body size of the block before, 0 for the first */
    uint32_t size;
} tag_t;

typedef struct free_link {
    tag_t *next;
    tag_t *prev;
} link_t;

struct list_heap {
    tag_t *free_list;
    tag_t *first;
    tag_t *end;       /* a used tag of size 0 that closes the memory */
    size_t free_bytes;
    size_t min_free;
};

static size_t   body(const tag_t *b)  { return b->size & ~(size_t)USED; }
static bool     used(const tag_t *b)  { return b->size & USED; }
static void    *mem(tag_t *b)         { return b + 1; }
static tag_t   *tag(void *p)          { return (tag_t *)p - 1; }
static link_t  *links(tag_t *b)       { return mem(b); }
static tag_t   *after(tag_t *b)       { return (tag_t *)((uint8_t *)mem(b) + body(b)); }
static tag_t   *before(tag_t *b)      { return (tag_t *)((uint8_t *)b - b->prev) - 1; }

static size_t round_up(size_t n)
{
    if (n < MIN_BODY) n = MIN_BODY;
    return (n + ALIGN - 1u) & ~(size_t)(ALIGN - 1u);
}

static void list_add(list_heap_t *h, tag_t *b)
{
    links(b)->prev = NULL;
    links(b)->next = h->free_list;
    if (h->free_list) links(h->free_list)->prev = b;
    h->free_list = b;
}

static void list_del(list_heap_t *h, tag_t *b)
{
    link_t *l = links(b);
    if (l->prev) links(l->prev)->next = l->next;
    else h->free_list = l->next;
    if (l->next) links(l->next)->prev = l->prev;
}

/* Ends block `b` at `size` bytes when what is left can be a block; the rest is returned free. */
static void split(list_heap_t *h, tag_t *b, size_t size)
{
    size_t have = body(b);
    if (have < size + HDR + MIN_BODY) return;
    b->size = (uint32_t)size | (b->size & USED);
    tag_t *rest = after(b);
    rest->prev = (uint32_t)size;
    rest->size = (uint32_t)(have - size - HDR);
    after(rest)->prev = rest->size;
    tag_t *next = after(rest);
    if (!used(next)) {
        list_del(h, next);
        rest->size += (uint32_t)(HDR + body(next));
        after(rest)->prev = rest->size;
    }
    list_add(h, rest);
}

list_heap_t *list_heap_register(void *start, size_t size)
{
    uintptr_t lo = ((uintptr_t)start + ALIGN - 1u) & ~(uintptr_t)(ALIGN - 1u);
    uintptr_t hi = ((uintptr_t)start + size) & ~(uintptr_t)(ALIGN - 1u);
    size_t own = (sizeof(struct list_heap) + ALIGN - 1u) & ~(size_t)(ALIGN - 1u);
    if (!start || hi < lo || hi - lo < own + 2u * HDR + MIN_BODY) return NULL;
    list_heap_t *h = (list_heap_t *)lo;
    h->free_list = NULL;
    h->first = (tag_t *)(lo + own);
    h->end = (tag_t *)hi - 1;
    h->first->prev = 0;
    h->first->size = (uint32_t)((uint8_t *)h->end - (uint8_t *)mem(h->first));
    h->end->prev = h->first->size;
    h->end->size = USED;
    list_add(h, h->first);
    h->free_bytes = h->min_free = body(h->first);
    return h;
}

static size_t count_free(list_heap_t *h)
{
    size_t n = 0;
    for (tag_t *b = h->free_list; b; b = links(b)->next) n += body(b);
    return n;
}

static void note(list_heap_t *h)
{
    h->free_bytes = count_free(h);
    if (h->free_bytes < h->min_free) h->min_free = h->free_bytes;
}

void *list_heap_malloc(list_heap_t *h, size_t size)
{
    return list_heap_aligned_alloc(h, size, ALIGN);
}

void *list_heap_aligned_alloc(list_heap_t *h, size_t size, size_t align)
{
    if (!h || !size || size > UINT32_MAX / 2u || (align & (align - 1u))) return NULL;
    size = round_up(size);
    if (align < ALIGN) align = ALIGN;
    for (tag_t *b = h->free_list; b; b = links(b)->next) {
        uintptr_t at = (uintptr_t)mem(b);
        uintptr_t to = (at + align - 1u) & ~(uintptr_t)(align - 1u);
        while (to != at && to - at < HDR + MIN_BODY) to += align;
        size_t skip = to - at;
        if (body(b) < skip + size) continue;
        if (skip) {
            size_t have = body(b);
            b->size = (uint32_t)(skip - HDR);
            tag_t *n = after(b);
            n->prev = b->size;
            n->size = (uint32_t)(have - skip);
            after(n)->prev = n->size;
            b = n;
        } else {
            list_del(h, b);
        }
        b->size |= USED;
        split(h, b, size);
        note(h);
        return mem(b);
    }
    return NULL;
}

void list_heap_free(list_heap_t *h, void *p)
{
    if (!h || !p) return;
    tag_t *b = tag(p);
    b->size &= ~USED;
    tag_t *n = after(b);
    if (!used(n)) {
        list_del(h, n);
        b->size += (uint32_t)(HDR + body(n));
    }
    if (b != h->first && !used(before(b))) {
        tag_t *f = before(b);
        f->size += (uint32_t)(HDR + body(b));
        b = f;
    } else {
        list_add(h, b);
    }
    after(b)->prev = b->size;
    note(h);
}

void *list_heap_realloc(list_heap_t *h, void *p, size_t size)
{
    if (!p) return list_heap_malloc(h, size);
    if (!size) {
        list_heap_free(h, p);
        return NULL;
    }
    if (size > UINT32_MAX / 2u) return NULL;
    tag_t *b = tag(p);
    size_t want = round_up(size), have = body(b);
    tag_t *n = after(b);
    if (want > have && !used(n) && have + HDR + body(n) >= want) {
        list_del(h, n);
        b->size += (uint32_t)(HDR + body(n));
        after(b)->prev = (uint32_t)body(b);
        have = body(b);
    }
    if (want <= have) {
        split(h, b, want);
        note(h);
        return p;
    }
    void *q = list_heap_malloc(h, size);
    if (!q) return NULL;
    memcpy(q, p, have);
    list_heap_free(h, p);
    return q;
}

size_t list_heap_block_size(void *p)
{
    return p ? body(tag(p)) : 0;
}

size_t list_heap_free_size(list_heap_t *h)
{
    return h ? h->free_bytes : 0;
}

bool list_heap_check(list_heap_t *h)
{
    size_t prev = 0, free_bytes = 0;
    bool prev_free = false;
    tag_t *b = h->first;
    for (; b < h->end; b = after(b)) {
        if (b->prev != prev || body(b) % ALIGN || body(b) < MIN_BODY || after(b) > h->end) return false;
        if (!used(b)) {
            if (prev_free) return false;
            free_bytes += body(b);
        }
        prev_free = !used(b);
        prev = body(b);
    }
    return b == h->end && b->prev == prev && b->size == USED && free_bytes == count_free(h);
}

void list_heap_get_info(list_heap_t *h, multi_heap_info_t *out)
{
    memset(out, 0, sizeof(*out));
    if (!h) return;
    for (tag_t *b = h->first; b < h->end; b = after(b)) {
        out->total_blocks++;
        if (used(b)) {
            out->allocated_blocks++;
            out->total_allocated_bytes += body(b);
        } else {
            out->free_blocks++;
            out->total_free_bytes += body(b);
            if (body(b) > out->largest_free_block) out->largest_free_block = body(b);
        }
    }
    out->minimum_free_bytes = h->min_free;
}
