#pragma once

#include <stddef.h>
#include <stdint.h>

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
 * A pool is one range, or several (NET-RAM-04): range 1 is the IRAM-only block the
 * kernel carves at boot, the overflow ranges are small blocks the loader takes from the
 * 8-bit heap, each sized to the load that opens it and handed back when it is empty. They
 * all live in one offset space, with a hole of one alignment unit between them, so extents
 * of two ranges never touch and never coalesce, and a block never straddles two. Allocation
 * prefers range 1.
 */

#define DUNEOS_EXEC_POOL_MAX_EXTENTS  32u
/* Only the plain ESP32 opens overflow ranges: the other targets build with 0 (CMakeLists.txt), which
 * compiles the overflow members and functions out and leaves their pool as small as it was. */
#ifndef DUNEOS_EXEC_POOL_MAX_OVERFLOW
#define DUNEOS_EXEC_POOL_MAX_OVERFLOW 4u
#endif
#define DUNEOS_EXEC_POOL_ALIGN        4u
/* An app under this many bytes never spills to the overflow: it is a command, gone before the
 * biggest app loads, and spilling it would hold 8-bit heap at an idle prompt. */
#define DUNEOS_EXEC_POOL_SPILL_MIN    4096u

typedef struct {
    size_t off;
    size_t len;
} duneos_exec_extent_t;

typedef struct {
    size_t base;    /* offset of the range in the pool's offset space */
    size_t size;    /* usable bytes, a multiple of the alignment      */
    void  *mem;     /* the caller's own handle on the memory behind it */
} duneos_exec_range_t;

typedef struct {
    size_t               size;     /* range 1 usable bytes, a multiple of the alignment */
#if DUNEOS_EXEC_POOL_MAX_OVERFLOW > 0
    size_t               nover;    /* overflow ranges held, sorted by base              */
    size_t               size2;    /* bytes held by all overflow ranges                 */
    duneos_exec_range_t  over[DUNEOS_EXEC_POOL_MAX_OVERFLOW];
#endif
    size_t               live;     /* blocks handed out and not yet freed               */
    size_t               nfree;
    duneos_exec_extent_t free[DUNEOS_EXEC_POOL_MAX_EXTENTS];
} duneos_exec_pool_t;

void duneos_exec_pool_init(duneos_exec_pool_t *p, size_t size);

#if DUNEOS_EXEC_POOL_MAX_OVERFLOW > 0
/* Adds an overflow range of `size` bytes that `mem` backs. 0 with its base offset in
 * *base, -EBUSY when every slot is taken, -EINVAL for a size of zero. */
int duneos_exec_pool_add_range(duneos_exec_pool_t *p, size_t size, void *mem, size_t *base);

/* Removes one overflow range that nothing lives in. 0 with its `mem` in *mem, -ENOENT when
 * there is none to remove. The loader calls it until it fails, handing each `mem` back. */
int duneos_exec_pool_drop_free_range(duneos_exec_pool_t *p, void **mem);

/* 1 when `off` lies in an overflow range, with that range's index in *idx when not NULL. */
int duneos_exec_pool_overflow_of(const duneos_exec_pool_t *p, size_t off, size_t *idx);
int duneos_exec_pool_in_range2(const duneos_exec_pool_t *p, size_t off);

/* Bytes a new overflow range must have to serve `len` that no extent serves: `len` rounded
 * up, or 0 when an extent already serves it, when `len` is over `bound` (the most the 8-bit
 * heap may hold for exec in all the overflow ranges together, this one included) or when
 * every range slot is taken. */
size_t duneos_exec_pool_overflow_need(const duneos_exec_pool_t *p, size_t len, size_t bound);
#endif

/* Best fit, taken from the low end of the extent so a hole never splits in two.
 * 0 with the offset in *off, -EINVAL for a zero length, -ENOMEM when no extent
 * is large enough (or the bookkeeping is full). */
int duneos_exec_pool_alloc(duneos_exec_pool_t *p, size_t len, size_t *off);

/* An app of at most this many bytes is resident or short-lived (a service, a
 * command): it goes to the high end of the pool, so the big foreground apps keep
 * one run of free space between the first of them and the services. */
#define DUNEOS_EXEC_POOL_TOP_MAX 10240u

/* Takes `len` from the high end of the highest extent that holds it. -ENOMEM when none does. */
int duneos_exec_pool_alloc_top(duneos_exec_pool_t *p, size_t len, size_t *off);

/* The loader's rule on a pool with one range: alloc_top for a load of at most
 * DUNEOS_EXEC_POOL_TOP_MAX, else (or when that fails) alloc. */
int duneos_exec_pool_alloc_zoned(duneos_exec_pool_t *p, size_t len, size_t *off);

#if DUNEOS_EXEC_POOL_MAX_OVERFLOW > 0
/* Same, from the overflow ranges only. -ENOMEM when there is none or nothing in them fits. */
int duneos_exec_pool_alloc_overflow(duneos_exec_pool_t *p, size_t len, size_t *off);

/* 1 when a load of `len` that range 1 could serve should still go to the overflow:
 * `keep` is not 0, `len` is within `bound` and not under DUNEOS_EXEC_POOL_SPILL_MIN, and taking it from range 1 would leave no
 * extent of `keep` bytes there. The biggest app a board runs needs one whole extent of
 * range 1 (a block never straddles the ranges), so the small ones that would break
 * it up go to the overflow first. 0 when range 1 cannot serve `len` anyway. */
int duneos_exec_pool_spill_first(const duneos_exec_pool_t *p, size_t len, size_t bound, size_t keep);

/* The loader's placement rule in one pure place: the overflow first when
 * spill_first says so, else range 1, else the overflow. 0 with the offset, or
 * -EAGAIN when only an overflow range the caller has yet to open (overflow_need above 0)
 * could serve, or -ENOMEM. After opening it, call again; if opening failed, call with
 * keep 0. */
int duneos_exec_pool_place(duneos_exec_pool_t *p, size_t len, size_t bound, size_t keep, size_t *off);

/* The ESP32-S3's take (EXEC-OVERFLOW-S3), the loader's own decision made pure. The range that
 * serves a load is the fixed pool's, else one the heap lends, sized to the load: `open` gets the
 * bytes the range must have and returns 0 once it added it (duneos_exec_pool_add_range), `release`
 * gives back every range nothing lives in. A range opened for a load that still finds no extent
 * is released at once, so a refused load holds nothing. 0 with the offset, or the error of the
 * pool (-ENOMEM) or of `open`. */
typedef struct {
    int  (*open)(void *ctx, size_t need);
    void (*release)(void *ctx);
    void  *ctx;
} duneos_exec_overflow_ops_t;
int duneos_exec_pool_take_lending(duneos_exec_pool_t *p, size_t len, size_t bound,
                                  const duneos_exec_overflow_ops_t *ops, size_t *off);

/* 0 when the heap, `heap_free` bytes of it free, can lend `need` and still keep `floor`. */
int duneos_exec_overflow_admit(size_t heap_free, size_t need, size_t floor);

/* 0 when the block [addr, addr+len) lies inside [lo, hi): the one window the 8-bit heap
 * shares with the instruction bus under a linear alias. -EFAULT otherwise (a block of RTC
 * fast RAM is executable and has no such alias). */
int duneos_exec_overflow_block_ok(uintptr_t addr, size_t len, uintptr_t lo, uintptr_t hi);
#endif

/* `len` is the length passed to alloc. 0, or -EINVAL when the range is outside
 * the pool or overlaps free space (a double free). */
int duneos_exec_pool_free(duneos_exec_pool_t *p, size_t off, size_t len);

size_t duneos_exec_pool_free_bytes(const duneos_exec_pool_t *p);
size_t duneos_exec_pool_largest(const duneos_exec_pool_t *p);
size_t duneos_exec_pool_used(const duneos_exec_pool_t *p);

/* Used / size of one range: 1 or 2. */
size_t duneos_exec_pool_range_used(const duneos_exec_pool_t *p, int range);
size_t duneos_exec_pool_range_size(const duneos_exec_pool_t *p, int range);
