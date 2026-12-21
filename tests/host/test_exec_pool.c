/*
 * kernel/duneos_loader/src/exec_pool.c — the exec pool's extent allocator
 * (MEM-01 D3), compiled from the shipped source. The pure module holds offsets
 * only, so a test can watch it hand out and take back a pool nobody maps.
 */

#include <errno.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>

#include "duneos/exec_pool.h"
#include "tassert.h"

#define POOL 65536u

static void test_fresh_pool(void)
{
    duneos_exec_pool_t p;
    duneos_exec_pool_init(&p, POOL);
    CHECK_INT(duneos_exec_pool_free_bytes(&p), POOL);
    CHECK_INT(duneos_exec_pool_largest(&p), POOL);
    CHECK_INT(duneos_exec_pool_used(&p), 0);
}

static void test_hole_is_reused(void)
{
    duneos_exec_pool_t p;
    size_t a, b, c, d;
    duneos_exec_pool_init(&p, POOL);
    CHECK_INT(duneos_exec_pool_alloc(&p, 20000, &a), 0);
    CHECK_INT(duneos_exec_pool_alloc(&p, 10000, &b), 0);
    CHECK_INT(duneos_exec_pool_alloc(&p, 5000, &c), 0);
    CHECK_INT(duneos_exec_pool_free(&p, b, 10000), 0);

    CHECK_INT(duneos_exec_pool_alloc(&p, 9000, &d), 0);
    CHECK_INT(d, b);
    CHECK(d >= a + 20000);
    CHECK_INT(duneos_exec_pool_largest(&p), POOL - 35000);
}

static void test_adjacent_frees_coalesce(void)
{
    duneos_exec_pool_t p;
    size_t a, b, c, d, e;
    duneos_exec_pool_init(&p, POOL);
    CHECK_INT(duneos_exec_pool_alloc(&p, 8000, &a), 0);
    CHECK_INT(duneos_exec_pool_alloc(&p, 8000, &b), 0);
    CHECK_INT(duneos_exec_pool_alloc(&p, 8000, &c), 0);
    CHECK_INT(duneos_exec_pool_alloc(&p, 8000, &d), 0);
    CHECK_INT(duneos_exec_pool_free(&p, b, 8000), 0);
    CHECK_INT(duneos_exec_pool_free(&p, c, 8000), 0);

    CHECK_INT(duneos_exec_pool_largest(&p) >= 16000, 1);
    CHECK_INT(duneos_exec_pool_alloc(&p, 16000, &e), 0);
    CHECK_INT(e, b);
    (void)a; (void)d;
}

static void test_top_block_is_reclaimed(void)
{
    duneos_exec_pool_t p;
    size_t a, b;
    duneos_exec_pool_init(&p, POOL);
    CHECK_INT(duneos_exec_pool_alloc(&p, 30000, &a), 0);
    CHECK_INT(duneos_exec_pool_alloc(&p, 20000, &b), 0);
    CHECK_INT(duneos_exec_pool_free(&p, b, 20000), 0);
    CHECK_INT(duneos_exec_pool_used(&p), 30000);
    CHECK_INT(duneos_exec_pool_largest(&p), POOL - 30000);
    CHECK_INT(duneos_exec_pool_free(&p, a, 30000), 0);
    CHECK_INT(duneos_exec_pool_largest(&p), POOL);
}

static void test_full_pool_reports_largest_extent(void)
{
    duneos_exec_pool_t p;
    size_t a, b, c, x;
    duneos_exec_pool_init(&p, POOL);
    CHECK_INT(duneos_exec_pool_alloc(&p, 30000, &a), 0);
    CHECK_INT(duneos_exec_pool_alloc(&p, 21084, &b), 0);
    CHECK_INT(duneos_exec_pool_alloc(&p, POOL - 51084 - 4000, &c), 0);
    CHECK_INT(duneos_exec_pool_free(&p, a, 30000), 0);

    CHECK_INT(duneos_exec_pool_alloc(&p, 30004, &x), -ENOMEM);
    CHECK_INT(duneos_exec_pool_largest(&p), 30000);
    CHECK_INT(duneos_exec_pool_free_bytes(&p), 34000);
    CHECK_INT(duneos_exec_pool_alloc(&p, 30000, &x), 0);
    CHECK_INT(duneos_exec_pool_alloc(&p, 5000, &x), -ENOMEM);
    CHECK_INT(duneos_exec_pool_alloc(&p, POOL + 1, &x), -ENOMEM);
    (void)b; (void)c;
}

static void test_offsets_are_aligned(void)
{
    duneos_exec_pool_t p;
    size_t off;
    duneos_exec_pool_init(&p, POOL + 3);
    CHECK_INT(p.size, POOL);
    for (size_t len = 1; len < 40; len += 3) {
        CHECK_INT(duneos_exec_pool_alloc(&p, len, &off), 0);
        CHECK_INT(off % DUNEOS_EXEC_POOL_ALIGN, 0);
    }
    CHECK_INT(duneos_exec_pool_alloc(&p, 0, &off), -EINVAL);
}

static void test_bad_frees_are_refused(void)
{
    duneos_exec_pool_t p;
    size_t a;
    duneos_exec_pool_init(&p, POOL);
    CHECK_INT(duneos_exec_pool_alloc(&p, 100, &a), 0);
    CHECK_INT(duneos_exec_pool_free(&p, a, 100), 0);
    CHECK_INT(duneos_exec_pool_free(&p, a, 100), -EINVAL);
    CHECK_INT(duneos_exec_pool_free(&p, POOL, 4), -EINVAL);
    CHECK_INT(duneos_exec_pool_free(&p, 2, 4), -EINVAL);
}

typedef struct { size_t off, len; int live; } blk_t;

static void test_random_sequence_never_overlaps_or_leaks(void)
{
    enum { N = 24, STEPS = 4000 };
    duneos_exec_pool_t p;
    blk_t blk[N] = { { 0, 0, 0 } };
    unsigned seed = 12345u;
    duneos_exec_pool_init(&p, POOL);

    for (int step = 0; step < STEPS; step++) {
        seed = seed * 1103515245u + 12345u;
        int i = (int)((seed >> 16) % N);
        if (blk[i].live) {
            CHECK_INT(duneos_exec_pool_free(&p, blk[i].off, blk[i].len), 0);
            blk[i].live = 0;
        } else {
            seed = seed * 1103515245u + 12345u;
            size_t len = 1 + ((seed >> 16) % 9000u);
            size_t off;
            if (duneos_exec_pool_alloc(&p, len, &off) == 0) {
                blk[i].off = off; blk[i].len = len; blk[i].live = 1;
            }
        }

        size_t live_bytes = 0;
        for (int a = 0; a < N; a++) {
            if (!blk[a].live) continue;
            size_t alen = (blk[a].len + 3u) & ~3u;
            live_bytes += alen;
            CHECK(blk[a].off + alen <= POOL);
            for (int b = a + 1; b < N; b++) {
                if (!blk[b].live) continue;
                size_t blen = (blk[b].len + 3u) & ~3u;
                CHECK(blk[a].off + alen <= blk[b].off || blk[b].off + blen <= blk[a].off);
            }
        }
        CHECK_INT(duneos_exec_pool_free_bytes(&p) + live_bytes, POOL);
    }
    for (int i = 0; i < N; i++)
        if (blk[i].live) CHECK_INT(duneos_exec_pool_free(&p, blk[i].off, blk[i].len), 0);
    CHECK_INT(duneos_exec_pool_largest(&p), POOL);
    CHECK_INT(p.nfree, 1);
}

static void test_range2_is_used_only_when_range1_cannot_serve(void)
{
    duneos_exec_pool_t p;
    size_t base, a, b;
    duneos_exec_pool_init(&p, 20000);
    CHECK_INT(duneos_exec_pool_add_range(&p, 8000, &base), 0);
    CHECK(base > 20000);
    CHECK_INT(duneos_exec_pool_alloc(&p, 12000, &a), 0);
    CHECK(a < 20000);
    CHECK_INT(duneos_exec_pool_alloc(&p, 4000, &b), 0);
    CHECK(b < 20000);
    CHECK_INT(duneos_exec_pool_range_used(&p, 1), 16000);
    CHECK_INT(duneos_exec_pool_range_used(&p, 2), 0);
    CHECK_INT(duneos_exec_pool_alloc(&p, 5000, &b), 0);
    CHECK_INT(duneos_exec_pool_in_range2(&p, b), 1);
    CHECK_INT(b, base);
    CHECK_INT(duneos_exec_pool_range_used(&p, 2), 5000);
}

static void test_frees_coalesce_inside_a_range_only(void)
{
    duneos_exec_pool_t p;
    size_t base, a, b;
    duneos_exec_pool_init(&p, 8000);
    CHECK_INT(duneos_exec_pool_add_range(&p, 8000, &base), 0);
    CHECK_INT(duneos_exec_pool_alloc(&p, 8000, &a), 0);
    CHECK_INT(duneos_exec_pool_alloc(&p, 8000, &b), 0);
    CHECK_INT(a, 0);
    CHECK_INT(b, base);
    CHECK_INT(duneos_exec_pool_free(&p, a, 8000), 0);
    CHECK_INT(duneos_exec_pool_free(&p, b, 8000), 0);
    CHECK_INT(p.nfree, 2);
    CHECK_INT(duneos_exec_pool_largest(&p), 8000);
}

static void test_a_block_never_straddles_the_two_ranges(void)
{
    duneos_exec_pool_t p;
    size_t base, a, x;
    duneos_exec_pool_init(&p, 8000);
    CHECK_INT(duneos_exec_pool_add_range(&p, 8000, &base), 0);
    CHECK_INT(duneos_exec_pool_alloc(&p, 4000, &a), 0);
    CHECK_INT(duneos_exec_pool_alloc(&p, 8004, &x), -ENOMEM);
    CHECK_INT(duneos_exec_pool_alloc(&p, 4000, &x), 0);
    CHECK_INT(duneos_exec_pool_alloc(&p, 8000, &x), 0);
    CHECK_INT(x, base);
    CHECK_INT(duneos_exec_pool_free(&p, 7000, 2000), -EINVAL);
}

static void test_overflow_is_bounded(void)
{
    duneos_exec_pool_t p;
    size_t base;
    duneos_exec_pool_init(&p, 8000);
    CHECK_INT(duneos_exec_pool_overflow_need(&p, 3620, 12288), 3620);
    CHECK_INT(duneos_exec_pool_overflow_need(&p, 3617, 12288), 3620);
    CHECK_INT(duneos_exec_pool_overflow_need(&p, 12288, 12288), 12288);
    CHECK_INT(duneos_exec_pool_overflow_need(&p, 12289, 12288), 0);
    CHECK_INT(duneos_exec_pool_overflow_need(&p, 0, 12288), 0);
    CHECK_INT(duneos_exec_pool_add_range(&p, 4096, &base), 0);
    CHECK_INT(duneos_exec_pool_overflow_need(&p, 100, 12288), 0);
    CHECK_INT(duneos_exec_pool_add_range(&p, 4096, &base), -EBUSY);
    CHECK_INT(duneos_exec_pool_add_range(&p, 0, &base), -EINVAL);
}

static void test_range2_is_released_when_its_last_block_is_freed(void)
{
    duneos_exec_pool_t p;
    size_t base, a, b, c;
    duneos_exec_pool_init(&p, 8000);
    CHECK_INT(duneos_exec_pool_drop_range(&p), -ENOENT);
    CHECK_INT(duneos_exec_pool_add_range(&p, 8000, &base), 0);
    CHECK_INT(duneos_exec_pool_alloc(&p, 8000, &a), 0);
    CHECK_INT(duneos_exec_pool_alloc(&p, 3000, &b), 0);
    CHECK_INT(duneos_exec_pool_alloc(&p, 3000, &c), 0);
    CHECK_INT(duneos_exec_pool_drop_range(&p), -EBUSY);
    CHECK_INT(duneos_exec_pool_free(&p, b, 3000), 0);
    CHECK_INT(duneos_exec_pool_drop_range(&p), -EBUSY);
    CHECK_INT(duneos_exec_pool_free(&p, c, 3000), 0);
    CHECK_INT(duneos_exec_pool_drop_range(&p), 0);
    CHECK_INT(p.size2, 0);
    CHECK_INT(duneos_exec_pool_range_size(&p, 2), 0);
    CHECK_INT(duneos_exec_pool_free_bytes(&p), 0);
    CHECK_INT(duneos_exec_pool_used(&p), 8000);
    CHECK_INT(duneos_exec_pool_free(&p, a, 8000), 0);
    CHECK_INT(duneos_exec_pool_used(&p), 0);
    CHECK_INT(duneos_exec_pool_add_range(&p, 4000, &base), 0);
}

int main(void)
{
    test_fresh_pool();
    test_hole_is_reused();
    test_adjacent_frees_coalesce();
    test_top_block_is_reclaimed();
    test_full_pool_reports_largest_extent();
    test_offsets_are_aligned();
    test_bad_frees_are_refused();
    test_random_sequence_never_overlaps_or_leaks();
    test_range2_is_used_only_when_range1_cannot_serve();
    test_frees_coalesce_inside_a_range_only();
    test_a_block_never_straddles_the_two_ranges();
    test_overflow_is_bounded();
    test_range2_is_released_when_its_last_block_is_freed();
    return t_report("test_exec_pool");
}
