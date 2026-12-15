#include "duneos/exec_pool.h"

#include <errno.h>

static size_t round_up(size_t n)
{
    return (n + (DUNEOS_EXEC_POOL_ALIGN - 1u)) & ~(size_t)(DUNEOS_EXEC_POOL_ALIGN - 1u);
}

void duneos_exec_pool_init(duneos_exec_pool_t *p, size_t size)
{
    p->size  = size & ~(size_t)(DUNEOS_EXEC_POOL_ALIGN - 1u);
    p->live  = 0;
    p->nfree = 0;
    if (p->size > 0) {
        p->free[0].off = 0;
        p->free[0].len = p->size;
        p->nfree       = 1;
    }
}

int duneos_exec_pool_alloc(duneos_exec_pool_t *p, size_t len, size_t *off)
{
    if (len == 0) return -EINVAL;
    if (len > p->size) return -ENOMEM;
    len = round_up(len);

    /* Every live block can border at most one more free extent than the last, so
     * capping live blocks one under the table keeps a free() from ever finding
     * the table full. */
    if (p->live + 1u >= DUNEOS_EXEC_POOL_MAX_EXTENTS) return -ENOMEM;

    size_t best = p->nfree;
    for (size_t i = 0; i < p->nfree; i++) {
        if (p->free[i].len < len) continue;
        if (best == p->nfree || p->free[i].len < p->free[best].len) best = i;
    }
    if (best == p->nfree) return -ENOMEM;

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

int duneos_exec_pool_free(duneos_exec_pool_t *p, size_t off, size_t len)
{
    if (len == 0) return -EINVAL;
    len = round_up(len);
    if (off % DUNEOS_EXEC_POOL_ALIGN || off > p->size || len > p->size - off) return -EINVAL;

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
    return p->size - duneos_exec_pool_free_bytes(p);
}
