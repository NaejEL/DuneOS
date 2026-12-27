#include "duneos/dheap_regions.h"

#include <string.h>

#include "dheap_port.h"

typedef struct {
    dheap_t  *heap;                    /* NULL until the late memory is free */
    uintptr_t start, end;
    uintptr_t late_end;
    uint32_t  caps;                    /* all levels */
    uint32_t  level[DHEAP_LEVELS];
    uint32_t  lock;
} region_t;

/* Filled from one end and never emptied: a reader needs the count, and no lock. */
static region_t s_region[DHEAP_REGIONS_MAX];
static uint32_t s_count, s_add_lock;

static inline uint32_t count(void) { return __atomic_load_n(&s_count, __ATOMIC_ACQUIRE); }

static region_t *owner(const void *p)
{
    uintptr_t x = (uintptr_t)p;
    for (uint32_t i = count(); i-- > 0;) {
        region_t *r = &s_region[i];
        if (x - r->start < r->end - r->start && r->heap) return r;
    }
    return NULL;
}

bool dheap_regions_add(const dheap_piece_t *piece)
{
    region_t r = { .start = piece->start, .end = piece->end, .late_end = piece->late_end };
    for (unsigned l = 0; l < DHEAP_LEVELS; l++) r.caps |= r.level[l] = piece->caps.level[l];
    if (r.end > r.start) {
        r.heap = dheap_init((void *)r.start, r.end - r.start, r.late_end - r.end);
        if (!r.heap) return false;
    }
    uint32_t was = dheap_lock(&s_add_lock), i = s_count;
    bool room = i < DHEAP_REGIONS_MAX;
    if (room) {
        s_region[i] = r;
        __atomic_store_n(&s_count, i + 1u, __ATOMIC_RELEASE);
    }
    dheap_unlock(&s_add_lock, was);
    return room;
}

void dheap_regions_late(void)
{
    for (uint32_t i = 0, n = count(); i < n; i++) {
        region_t *r = &s_region[i];
        if (r->late_end <= r->end) continue;
        uint32_t was = dheap_lock(&r->lock);
        if (r->heap) {
            if (dheap_join(r->heap, r->late_end)) r->end = r->late_end;
        } else {
            r->heap = dheap_init((void *)r->start, r->late_end - r->start, 0);
            r->end = r->late_end;
        }
        r->late_end = r->end;
        dheap_unlock(&r->lock, was);
    }
}

/* A full region is passed over without its lock. A block another core has in hand for a moment is missed that way, so
 * nothing is refused before every region was asked under its lock. */
void *dheap_regions_alloc(size_t size, size_t align, uint32_t caps)
{
    region_t *last = s_region + count();
    bool skipped = false;
    for (unsigned look = 0; look < (skipped ? 2u : 1u) * DHEAP_LEVELS; look++) {
        for (region_t *r = last; r-- > s_region;) {
            if (!(r->level[look % DHEAP_LEVELS] & caps) || (r->caps & caps) != caps || !r->heap) continue;
            if (look < DHEAP_LEVELS && !dheap_may_fit(r->heap, size)) {
                skipped = true;
                continue;
            }
            uint32_t was = dheap_lock(&r->lock);
            void *p = dheap_alloc(r->heap, size, align);
            dheap_unlock(&r->lock, was);
            if (p) return p;
        }
    }
    return NULL;
}

dheap_error_t dheap_regions_free(void *p)
{
    region_t *r = owner(p);
    if (!r) return DHEAP_NOT_A_BLOCK;
    uint32_t was = dheap_lock(&r->lock);
    dheap_error_t bad = dheap_free(r->heap, p);
    dheap_unlock(&r->lock, was);
    return bad;
}

dheap_error_t dheap_regions_inspect(const void *p)
{
    region_t *r = owner(p);
    if (!r) return DHEAP_NOT_A_BLOCK;
    uint32_t was = dheap_lock(&r->lock);
    dheap_error_t bad = dheap_inspect(r->heap, p);
    dheap_unlock(&r->lock, was);
    return bad;
}

void *dheap_regions_realloc(void *p, size_t size, size_t align, uint32_t caps, dheap_error_t *bad)
{
    region_t *r = owner(p);
    *bad = DHEAP_NOT_A_BLOCK;
    if (!r) return NULL;
    uint32_t was = dheap_lock(&r->lock);
    *bad = dheap_inspect(r->heap, p);
    bool done = !*bad && (r->caps & caps) == caps && ((uintptr_t)p & (align - 1u)) == 0 && dheap_resize(r->heap, p, size);
    dheap_unlock(&r->lock, was);
    if (*bad) return NULL;
    if (done) return p;

    void *q = dheap_regions_alloc(size, align, caps);
    if (!q) return NULL;
    size_t had = dheap_block_size(p);
    memcpy(q, p, had < size ? had : size);
    *bad = dheap_regions_free(p);
    return q;
}

void dheap_regions_info(uint32_t caps, dheap_info_t *out)
{
    *out = (dheap_info_t){ 0 };
    for (uint32_t i = 0, n = count(); i < n; i++) {
        region_t *r = &s_region[i];
        if ((r->caps & caps) != caps || !r->heap) continue;
        uint32_t was = dheap_lock(&r->lock);
        size_t total = dheap_capacity(r->heap), bytes = dheap_free_bytes(r->heap);
        size_t min = dheap_min_free(r->heap), largest = dheap_largest(r->heap);
        dheap_unlock(&r->lock, was);
        out->total += total;
        out->free += bytes;
        out->min_free += min;
        if (largest > out->largest) out->largest = largest;
    }
}

bool dheap_regions_look(unsigned i, void (*look)(const dheap_t *h, uintptr_t start, uintptr_t end, uint32_t caps, void *arg),
                        void *arg)
{
    if (i >= count()) return false;
    region_t *r = &s_region[i];
    if (!r->heap) return true;
    uint32_t was = dheap_lock(&r->lock);
    look(r->heap, r->start, r->end, r->caps, arg);
    dheap_unlock(&r->lock, was);
    return true;
}

#ifdef DHEAP_TESTS
void dheap_regions_reset(void)
{
    memset(s_region, 0, sizeof(s_region));
    s_count = 0;
}
#endif
