#include "duneos/exec_pool.h"

#include <errno.h>

static size_t round_up(size_t n)
{
    return (n + (DUNEOS_EXEC_POOL_ALIGN - 1u)) & ~(size_t)(DUNEOS_EXEC_POOL_ALIGN - 1u);
}

void duneos_exec_pool_init(duneos_exec_pool_t *p, size_t size)
{
    p->size  = size & ~(size_t)(DUNEOS_EXEC_POOL_ALIGN - 1u);
#if DUNEOS_EXEC_POOL_MAX_OVERFLOW > 0
    p->nover = 0;
    p->size2 = 0;
#endif
    p->live  = 0;
    p->nfree = 0;
    if (p->size > 0) {
        p->free[0].off = 0;
        p->free[0].len = p->size;
        p->nfree       = 1;
    }
}

#if DUNEOS_EXEC_POOL_MAX_OVERFLOW > 0
int duneos_exec_pool_overflow_of(const duneos_exec_pool_t *p, size_t off, size_t *idx)
{
    for (size_t i = 0; i < p->nover; i++) {
        if (off >= p->over[i].base && off - p->over[i].base < p->over[i].size) {
            if (idx) *idx = i;
            return 1;
        }
    }
    return 0;
}

static int in_range2(const duneos_exec_pool_t *p, size_t off)
{
    return duneos_exec_pool_overflow_of(p, off, NULL);
}

int duneos_exec_pool_add_range(duneos_exec_pool_t *p, size_t size, void *mem, size_t *base)
{
    size &= ~(size_t)(DUNEOS_EXEC_POOL_ALIGN - 1u);
    if (size == 0) return -EINVAL;
    if (p->nover >= DUNEOS_EXEC_POOL_MAX_OVERFLOW) return -EBUSY;
    if (p->nfree >= DUNEOS_EXEC_POOL_MAX_EXTENTS) return -ENOMEM;
    size_t at = p->nover == 0 ? p->size + DUNEOS_EXEC_POOL_ALIGN
                              : p->over[p->nover - 1u].base + p->over[p->nover - 1u].size +
                                    DUNEOS_EXEC_POOL_ALIGN;
    p->over[p->nover].base = at;
    p->over[p->nover].size = size;
    p->over[p->nover].mem  = mem;
    p->nover++;
    p->size2 += size;
    p->free[p->nfree].off = at;
    p->free[p->nfree].len = size;
    p->nfree++;
    if (base) *base = at;
    return 0;
}

int duneos_exec_pool_drop_free_range(duneos_exec_pool_t *p, void **mem)
{
    for (size_t i = 0; i < p->nover; i++) {
        for (size_t f = 0; f < p->nfree; f++) {
            if (p->free[f].off != p->over[i].base || p->free[f].len != p->over[i].size) continue;
            for (size_t k = f; k + 1u < p->nfree; k++) p->free[k] = p->free[k + 1u];
            p->nfree--;
            if (mem) *mem = p->over[i].mem;
            p->size2 -= p->over[i].size;
            for (size_t k = i; k + 1u < p->nover; k++) p->over[k] = p->over[k + 1u];
            p->nover--;
            return 0;
        }
    }
    return -ENOENT;
}

int duneos_exec_pool_in_range2(const duneos_exec_pool_t *p, size_t off)
{
    return in_range2(p, off);
}

size_t duneos_exec_pool_overflow_need(const duneos_exec_pool_t *p, size_t len, size_t bound)
{
    if (len == 0 || p->nover >= DUNEOS_EXEC_POOL_MAX_OVERFLOW) return 0;
    len = round_up(len);
    if (len > bound || p->size2 > bound - len) return 0;
    for (size_t i = 0; i < p->nfree; i++)
        if (in_range2(p, p->free[i].off) && p->free[i].len >= len) return 0;
    return len;
}

static size_t over_bytes(const duneos_exec_pool_t *p)
{
    return p->size2;
}
#else
static int in_range2(const duneos_exec_pool_t *p, size_t off)
{
    (void)p; (void)off;
    return 0;
}

static size_t over_bytes(const duneos_exec_pool_t *p)
{
    (void)p;
    return 0;
}
#endif

static size_t best_fit(const duneos_exec_pool_t *p, size_t len, int in_second)
{
    size_t best = p->nfree;
    for (size_t i = 0; i < p->nfree; i++) {
        if (in_range2(p, p->free[i].off) != in_second) continue;
        if (p->free[i].len < len) continue;
        if (best == p->nfree || p->free[i].len < p->free[best].len) best = i;
    }
    return best;
}

static int take(duneos_exec_pool_t *p, size_t len, size_t best, size_t *off)
{
    *off = p->free[best].off;
    p->free[best].off += len;
    p->free[best].len -= len;
    if (p->free[best].len == 0) {
        for (size_t i = best; i + 1u < p->nfree; i++) p->free[i] = p->free[i + 1u];
        p->nfree--;
    }
    p->live++;
    return 0;
}

int duneos_exec_pool_alloc(duneos_exec_pool_t *p, size_t len, size_t *off)
{
    if (len == 0) return -EINVAL;
    if (len > p->size && len > over_bytes(p)) return -ENOMEM;
    len = round_up(len);

    /* Every live block can border at most one more free extent than the last, so
     * capping live blocks one under the table keeps a free() from ever finding
     * the table full. */
    if (p->live + 1u >= DUNEOS_EXEC_POOL_MAX_EXTENTS) return -ENOMEM;

    size_t best = best_fit(p, len, 0);
#if DUNEOS_EXEC_POOL_MAX_OVERFLOW > 0
    if (best == p->nfree) best = best_fit(p, len, 1);
#endif
    if (best == p->nfree) return -ENOMEM;
    return take(p, len, best, off);
}

int duneos_exec_pool_alloc_top(duneos_exec_pool_t *p, size_t len, size_t *off)
{
    if (len == 0) return -EINVAL;
    len = round_up(len);
    if (p->live + 1u >= DUNEOS_EXEC_POOL_MAX_EXTENTS) return -ENOMEM;

    size_t at = p->nfree;
    for (size_t i = 0; i < p->nfree; i++)
        if (!in_range2(p, p->free[i].off) && p->free[i].len >= len) at = i;
    if (at == p->nfree) return -ENOMEM;

    *off = p->free[at].off + p->free[at].len - len;
    p->free[at].len -= len;
    if (p->free[at].len == 0) {
        for (size_t i = at; i + 1u < p->nfree; i++) p->free[i] = p->free[i + 1u];
        p->nfree--;
    }
    p->live++;
    return 0;
}

int duneos_exec_pool_alloc_zoned(duneos_exec_pool_t *p, size_t len, size_t *off)
{
    if (len != 0 && round_up(len) <= DUNEOS_EXEC_POOL_TOP_MAX) {
        int rc = duneos_exec_pool_alloc_top(p, len, off);
        if (rc != -ENOMEM) return rc;
    }
    return duneos_exec_pool_alloc(p, len, off);
}

#if DUNEOS_EXEC_POOL_MAX_OVERFLOW > 0

int duneos_exec_pool_alloc_overflow(duneos_exec_pool_t *p, size_t len, size_t *off)
{
    if (len == 0) return -EINVAL;
    if (p->nover == 0 || len > p->size2) return -ENOMEM;
    len = round_up(len);
    if (p->live + 1u >= DUNEOS_EXEC_POOL_MAX_EXTENTS) return -ENOMEM;

    size_t best = best_fit(p, len, 1);
    if (best == p->nfree) return -ENOMEM;
    return take(p, len, best, off);
}

int duneos_exec_pool_spill_first(const duneos_exec_pool_t *p, size_t len, size_t bound, size_t keep)
{
    if (keep == 0 || len == 0) return 0;
    len = round_up(len);
    if (len > bound || len < DUNEOS_EXEC_POOL_SPILL_MIN) return 0;
    size_t best = best_fit(p, len, 0);
    if (best == p->nfree) return 0;
    size_t largest_after = 0;
    for (size_t i = 0; i < p->nfree; i++) {
        if (in_range2(p, p->free[i].off)) continue;
        size_t l = p->free[i].len - (i == best ? len : 0);
        if (l > largest_after) largest_after = l;
    }
    return largest_after < keep;
}

int duneos_exec_pool_place(duneos_exec_pool_t *p, size_t len, size_t bound, size_t keep, size_t *off)
{
    int spill = duneos_exec_pool_spill_first(p, len, bound, keep);
    if (spill && duneos_exec_pool_alloc_overflow(p, len, off) == 0) return 0;
    if (spill && duneos_exec_pool_overflow_need(p, len, bound) > 0) return -EAGAIN;
    int rc = duneos_exec_pool_alloc(p, len, off);
    if (rc == 0 || rc == -EINVAL) return rc;
    if (duneos_exec_pool_alloc_overflow(p, len, off) == 0) return 0;
    return duneos_exec_pool_overflow_need(p, len, bound) > 0 ? -EAGAIN : -ENOMEM;
}

int duneos_exec_pool_take_lending(duneos_exec_pool_t *p, size_t len, size_t bound,
                                  const duneos_exec_overflow_ops_t *ops, size_t *off)
{
    int rc = duneos_exec_pool_alloc_zoned(p, len, off);
    if (rc != -ENOMEM) return rc;
    size_t need = duneos_exec_pool_overflow_need(p, len, bound);
    if (need == 0) return -ENOMEM;
    int orc = ops->open(ops->ctx, need);
    if (orc != 0) return orc;
    rc = duneos_exec_pool_alloc_zoned(p, len, off);
    if (rc != 0) ops->release(ops->ctx);
    return rc;
}

int duneos_exec_overflow_admit(size_t heap_free, size_t need, size_t floor)
{
    return heap_free >= need && heap_free - need >= floor ? 0 : -ENOMEM;
}

int duneos_exec_overflow_block_ok(uintptr_t addr, size_t len, uintptr_t lo, uintptr_t hi)
{
    return addr >= lo && addr < hi && len <= hi - addr ? 0 : -EFAULT;
}
#endif

int duneos_exec_pool_free(duneos_exec_pool_t *p, size_t off, size_t len)
{
    if (len == 0) return -EINVAL;
    len = round_up(len);
    if (off % DUNEOS_EXEC_POOL_ALIGN) return -EINVAL;
    int fits1 = off <= p->size && len <= p->size - off;
#if DUNEOS_EXEC_POOL_MAX_OVERFLOW > 0
    size_t r;
    int fits2 = duneos_exec_pool_overflow_of(p, off, &r) &&
                len <= p->over[r].size - (off - p->over[r].base);
#else
    int fits2 = 0;
#endif
    if (!fits1 && !fits2) return -EINVAL;

    size_t at = 0;
    while (at < p->nfree && p->free[at].off < off) at++;
    if (at > 0 && p->free[at - 1u].off + p->free[at - 1u].len > off) return -EINVAL;
    if (at < p->nfree && off + len > p->free[at].off) return -EINVAL;

    int joins_prev = at > 0 && p->free[at - 1u].off + p->free[at - 1u].len == off;
    int joins_next = at < p->nfree && off + len == p->free[at].off;

    if (joins_prev && joins_next) {
        p->free[at - 1u].len += len + p->free[at].len;
        for (size_t i = at; i + 1u < p->nfree; i++) p->free[i] = p->free[i + 1u];
        p->nfree--;
    } else if (joins_prev) {
        p->free[at - 1u].len += len;
    } else if (joins_next) {
        p->free[at].off = off;
        p->free[at].len += len;
    } else {
        if (p->nfree >= DUNEOS_EXEC_POOL_MAX_EXTENTS) return -EINVAL;
        for (size_t i = p->nfree; i > at; i--) p->free[i] = p->free[i - 1u];
        p->free[at].off = off;
        p->free[at].len = len;
        p->nfree++;
    }
    if (p->live > 0) p->live--;
    return 0;
}

size_t duneos_exec_pool_free_bytes(const duneos_exec_pool_t *p)
{
    size_t total = 0;
    for (size_t i = 0; i < p->nfree; i++) total += p->free[i].len;
    return total;
}

size_t duneos_exec_pool_largest(const duneos_exec_pool_t *p)
{
    size_t best = 0;
    for (size_t i = 0; i < p->nfree; i++)
        if (p->free[i].len > best) best = p->free[i].len;
    return best;
}

size_t duneos_exec_pool_used(const duneos_exec_pool_t *p)
{
    return p->size + over_bytes(p) - duneos_exec_pool_free_bytes(p);
}

size_t duneos_exec_pool_range_size(const duneos_exec_pool_t *p, int range)
{
    return range == 2 ? over_bytes(p) : p->size;
}

size_t duneos_exec_pool_range_used(const duneos_exec_pool_t *p, int range)
{
    size_t free_in = 0;
    for (size_t i = 0; i < p->nfree; i++)
        if ((range == 2) == in_range2(p, p->free[i].off)) free_in += p->free[i].len;
    return duneos_exec_pool_range_size(p, range) - free_in;
}
