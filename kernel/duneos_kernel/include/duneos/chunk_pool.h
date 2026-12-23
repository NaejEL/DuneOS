#pragma once

/*
 * A fixed pool of equal chunks carved from one block of memory the allocator never sees. The free
 * list lives inside the free chunks, so the pool costs one small header. Only /tmp uses it
 * (vfs_tmp.c): the memory behind it may be reached through the data cache, so nothing that a
 * driver, an ISR or a stack touches may come from here.
 *
 * Not thread-safe: the caller holds its own lock.
 */

#include <errno.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    uint8_t *base;
    size_t   chunk;
    size_t   count;
    void    *free_head;
} chunk_pool_t;

/* count = bytes / chunk whole chunks; -EINVAL when the block holds none, is not word aligned
 * or the chunk cannot carry a link. */
static inline int chunk_pool_init(chunk_pool_t *p, void *base, size_t bytes, size_t chunk)
{
    memset(p, 0, sizeof(*p));
    if (!base || chunk < sizeof(void *) || chunk % sizeof(void *) != 0 ||
        (uintptr_t)base % sizeof(void *) != 0 || bytes < chunk) {
        return -EINVAL;
    }
    p->base = base;
    p->chunk = chunk;
    p->count = bytes / chunk;
    for (size_t i = p->count; i-- > 0;) {
        void **link = (void **)(p->base + i * chunk);
        *link = p->free_head;
        p->free_head = link;
    }
    return 0;
}

static inline int chunk_pool_owns(const chunk_pool_t *p, const void *ptr)
{
    const uint8_t *b = ptr;
    return p->count != 0 && b >= p->base && b < p->base + p->count * p->chunk;
}

static inline void *chunk_pool_alloc(chunk_pool_t *p)
{
    void **c = p->free_head;
    if (!c) {
        return NULL;
    }
    p->free_head = *c;
    return c;
}

/* 0, or -EINVAL for a pointer that is not the start of a chunk of this pool, -EALREADY for a
 * chunk that is already free. The list is left as it was in both cases. */
static inline int chunk_pool_release(chunk_pool_t *p, void *ptr)
{
    if (!chunk_pool_owns(p, ptr) || (size_t)((uint8_t *)ptr - p->base) % p->chunk != 0) {
        return -EINVAL;
    }
    size_t seen = 0;
    for (void **c = p->free_head; c && seen <= p->count; c = *c, seen++) {
        if (c == ptr) {
            return -EALREADY;
        }
    }
    void **link = ptr;
    *link = p->free_head;
    p->free_head = link;
    return 0;
}

#ifdef __cplusplus
}
#endif
