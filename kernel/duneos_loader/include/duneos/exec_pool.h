#pragma once

#include <stddef.h>

/*
 * Extent allocator for the loader's executable pool (MEM-01, ADR 008).
 *
 * Pure: it tracks offsets into a pool and never touches the pool's bytes, so
 * nothing here is written to IRAM and tests/host/test_exec_pool.c compiles the
 * shipped source. The loader owns the pool memory and the lock.
 *
 * Free space is a sorted list of non-adjacent extents. A freed extent anywhere
 * can serve a later, smaller or equal load, and neighbours coalesce, so a hole
 * under a live app is no longer lost until reboot.
 *
 * A pool is one range, or two (NET-RAM-04): range 1 is the IRAM-only block the
 * kernel carves at boot, range 2 the bounded overflow the loader takes from the
 * 8-bit heap while a load needs it. Both live in one offset space, with a hole
 * of one alignment unit between them, so extents of the two never touch and
 * never coalesce, and a block never straddles them. Allocation prefers range 1.
 */

#define DUNEOS_EXEC_POOL_MAX_EXTENTS 32u
#define DUNEOS_EXEC_POOL_ALIGN       4u

typedef struct {
    size_t off;
    size_t len;
} duneos_exec_extent_t;

typedef struct {
    size_t               size;     /* range 1 usable bytes, a multiple of the alignment */
    size_t               base2;    /* offset of range 2, 0 when absent */
    size_t               size2;    /* range 2 usable bytes, 0 when absent */
    size_t               live;     /* blocks handed out and not yet freed       */
    size_t               nfree;
    duneos_exec_extent_t free[DUNEOS_EXEC_POOL_MAX_EXTENTS];
} duneos_exec_pool_t;

void duneos_exec_pool_init(duneos_exec_pool_t *p, size_t size);

/* Adds range 2 of `size` bytes. 0 with its base offset in *base, -EBUSY when a
 * second range exists, -EINVAL for a size of zero. */
int duneos_exec_pool_add_range(duneos_exec_pool_t *p, size_t size, size_t *base);

/* Removes range 2 once nothing is live in it. 0, -ENOENT when there is none,
 * -EBUSY while a block lives there. */
int duneos_exec_pool_drop_range(duneos_exec_pool_t *p);

/* 1 when `off` lies in range 2. */
int duneos_exec_pool_in_range2(const duneos_exec_pool_t *p, size_t off);

/* Bytes range 2 must have to serve `len` that no extent serves: `len` rounded up,
 * or 0 when a second range is already held (it cannot grow) or `len` is over
 * `bound`, the most the 8-bit heap may hold for exec. */
size_t duneos_exec_pool_overflow_need(const duneos_exec_pool_t *p, size_t len, size_t bound);

/* Best fit, taken from the low end of the extent so a hole never splits in two.
 * 0 with the offset in *off, -EINVAL for a zero length, -ENOMEM when no extent
 * is large enough (or the bookkeeping is full). */
int duneos_exec_pool_alloc(duneos_exec_pool_t *p, size_t len, size_t *off);

/* Same, from range 2 only. -ENOMEM when there is no range 2 or nothing in it fits. */
int duneos_exec_pool_alloc_overflow(duneos_exec_pool_t *p, size_t len, size_t *off);

/* 1 when a load of `len` that range 1 could serve should still go to the overflow:
 * `keep` is not 0, `len` is within `bound`, and taking it from range 1 would leave no
 * extent of `keep` bytes there. The biggest app a board runs needs one whole extent of
 * range 1 (a block never straddles the ranges), so the small ones that would break
 * it up go to the overflow first. 0 when range 1 cannot serve `len` anyway. */
int duneos_exec_pool_spill_first(const duneos_exec_pool_t *p, size_t len, size_t bound, size_t keep);

/* The loader's placement rule in one pure place: the overflow first when
 * spill_first says so, else range 1, else the overflow. 0 with the offset, or
 * -EAGAIN when only a range 2 the caller has yet to open (overflow_need above 0) could
 * serve, or -ENOMEM. After opening it, call again; if opening failed, call with
 * keep 0. */
int duneos_exec_pool_place(duneos_exec_pool_t *p, size_t len, size_t bound, size_t keep, size_t *off);

/* `len` is the length passed to alloc. 0, or -EINVAL when the range is outside
 * the pool or overlaps free space (a double free). */
int duneos_exec_pool_free(duneos_exec_pool_t *p, size_t off, size_t len);

size_t duneos_exec_pool_free_bytes(const duneos_exec_pool_t *p);
size_t duneos_exec_pool_largest(const duneos_exec_pool_t *p);
size_t duneos_exec_pool_used(const duneos_exec_pool_t *p);

/* Used / size of one range: 1 or 2. */
size_t duneos_exec_pool_range_used(const duneos_exec_pool_t *p, int range);
size_t duneos_exec_pool_range_size(const duneos_exec_pool_t *p, int range);
