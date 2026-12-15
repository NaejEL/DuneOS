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
 */

#define DUNEOS_EXEC_POOL_MAX_EXTENTS 32u
#define DUNEOS_EXEC_POOL_ALIGN       4u

typedef struct {
    size_t off;
    size_t len;
} duneos_exec_extent_t;

typedef struct {
    size_t               size;     /* usable bytes, a multiple of the alignment */
    size_t               live;     /* blocks handed out and not yet freed       */
    size_t               nfree;
    duneos_exec_extent_t free[DUNEOS_EXEC_POOL_MAX_EXTENTS];
} duneos_exec_pool_t;

void duneos_exec_pool_init(duneos_exec_pool_t *p, size_t size);

/* Best fit, taken from the low end of the extent so a hole never splits in two.
 * 0 with the offset in *off, -EINVAL for a zero length, -ENOMEM when no extent
 * is large enough (or the bookkeeping is full). */
int duneos_exec_pool_alloc(duneos_exec_pool_t *p, size_t len, size_t *off);

/* `len` is the length passed to alloc. 0, or -EINVAL when the range is outside
 * the pool or overlaps free space (a double free). */
int duneos_exec_pool_free(duneos_exec_pool_t *p, size_t off, size_t len);

size_t duneos_exec_pool_free_bytes(const duneos_exec_pool_t *p);
size_t duneos_exec_pool_largest(const duneos_exec_pool_t *p);
size_t duneos_exec_pool_used(const duneos_exec_pool_t *p);
