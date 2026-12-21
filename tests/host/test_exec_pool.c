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

static int add(duneos_exec_pool_t *p, size_t size, size_t *base)
{
    return duneos_exec_pool_add_range(p, size, NULL, base);
}

static void test_range2_is_used_only_when_range1_cannot_serve(void)
{
    duneos_exec_pool_t p;
    size_t base, a, b;
    duneos_exec_pool_init(&p, 20000);
    CHECK_INT(add(&p, 8000, &base), 0);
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
    CHECK_INT(add(&p, 8000, &base), 0);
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
    CHECK_INT(add(&p, 8000, &base), 0);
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
    CHECK_INT(add(&p, 8192, &base), 0);
    CHECK_INT(duneos_exec_pool_overflow_need(&p, 100, 12288), 0);
    size_t at;
    CHECK_INT(duneos_exec_pool_alloc(&p, 8000, &at), 0);
    CHECK_INT(duneos_exec_pool_alloc(&p, 8192, &at), 0);
    CHECK_INT(duneos_exec_pool_overflow_need(&p, 4096, 12288), 4096);
    CHECK_INT(duneos_exec_pool_overflow_need(&p, 4100, 12288), 0);
    CHECK_INT(add(&p, 0, &base), -EINVAL);
}

static void test_the_slots_are_bounded(void)
{
    duneos_exec_pool_t p;
    size_t base;
    duneos_exec_pool_init(&p, 8000);
    for (size_t i = 0; i < DUNEOS_EXEC_POOL_MAX_OVERFLOW; i++) CHECK_INT(add(&p, 16, &base), 0);
    CHECK_INT(add(&p, 16, &base), -EBUSY);
    CHECK_INT(duneos_exec_pool_overflow_need(&p, 4000, 12288), 0);
}

static void test_ranges_are_released_when_their_last_block_is_freed(void)
{
    duneos_exec_pool_t p;
    size_t base1, base2, a, b, c;
    int tag1 = 1, tag2 = 2;
    void *mem = NULL;
    duneos_exec_pool_init(&p, 8000);
    CHECK_INT(duneos_exec_pool_drop_free_range(&p, &mem), -ENOENT);
    CHECK_INT(duneos_exec_pool_add_range(&p, 4000, &tag1, &base1), 0);
    CHECK_INT(duneos_exec_pool_add_range(&p, 8000, &tag2, &base2), 0);
    CHECK(base2 > base1 + 4000);
    CHECK_INT(duneos_exec_pool_alloc(&p, 8000, &a), 0);
    CHECK_INT(duneos_exec_pool_alloc(&p, 3000, &b), 0);
    CHECK_INT(b, base1);
    CHECK_INT(duneos_exec_pool_alloc(&p, 8000, &c), 0);
    CHECK_INT(c, base2);
    CHECK_INT(duneos_exec_pool_drop_free_range(&p, &mem), -ENOENT);
    CHECK_INT(duneos_exec_pool_free(&p, b, 3000), 0);
    CHECK_INT(duneos_exec_pool_drop_free_range(&p, &mem), 0);
    CHECK(mem == &tag1);
    CHECK_INT(p.size2, 8000);
    CHECK_INT(duneos_exec_pool_drop_free_range(&p, &mem), -ENOENT);
    CHECK_INT(duneos_exec_pool_free(&p, c, 8000), 0);
    CHECK_INT(duneos_exec_pool_drop_free_range(&p, &mem), 0);
    CHECK(mem == &tag2);
    CHECK_INT(p.size2, 0);
    CHECK_INT(duneos_exec_pool_range_size(&p, 2), 0);
    CHECK_INT(duneos_exec_pool_free_bytes(&p), 0);
    CHECK_INT(duneos_exec_pool_used(&p), 8000);
    CHECK_INT(duneos_exec_pool_free(&p, a, 8000), 0);
    CHECK_INT(duneos_exec_pool_used(&p), 0);
    CHECK_INT(add(&p, 4000, &base1), 0);
}

/* The reserved IRAM-only range of the M5Stack Core, as the board boot log reads it:
 * 69344 B from the end of the kernel's IRAM text, less the loader's 512 B guard. */
#define IRAM_ONLY 68832u
#define BOUND     12288u
#define KEEP      47216u

#define SHELL     19496u
#define BTN       432u
#define BATTERY   1252u
#define LAUNCHER  19972u
#define WIFI      5948u
#define IW        3620u
#define BALA      47212u

/* The loader's take: the pure placement, an overflow range opened (sized to the load) when it says so. */
static int place(duneos_exec_pool_t *p, size_t len, size_t keep, size_t *off)
{
    int rc = duneos_exec_pool_place(p, len, BOUND, keep, off);
    if (rc != -EAGAIN) return rc;
    size_t base;
    if (add(p, duneos_exec_pool_overflow_need(p, len, BOUND), &base) != 0) return -ENOMEM;
    return duneos_exec_pool_place(p, len, BOUND, keep, off);
}

static void test_spill_first_only_for_an_app_that_would_break_the_kept_extent(void)
{
    duneos_exec_pool_t p;
    duneos_exec_pool_init(&p, IRAM_ONLY);
    CHECK_INT(duneos_exec_pool_spill_first(&p, SHELL, BOUND, KEEP), 0);
    CHECK_INT(duneos_exec_pool_spill_first(&p, 5000, BOUND, 0), 0);
    CHECK_INT(duneos_exec_pool_spill_first(&p, BTN, BOUND, KEEP), 0);
    CHECK_INT(duneos_exec_pool_spill_first(&p, DUNEOS_EXEC_POOL_SPILL_MIN - 4, BOUND, IRAM_ONLY), 0);
    CHECK_INT(duneos_exec_pool_spill_first(&p, DUNEOS_EXEC_POOL_SPILL_MIN, BOUND, IRAM_ONLY - 1000), 1);
    CHECK_INT(duneos_exec_pool_spill_first(&p, BOUND + 4, BOUND, IRAM_ONLY), 0);
    CHECK_INT(duneos_exec_pool_spill_first(&p, BOUND, BOUND, IRAM_ONLY), 1);
    CHECK_INT(duneos_exec_pool_spill_first(&p, 0, BOUND, IRAM_ONLY), 0);
}

static void test_the_biggest_app_finds_one_whole_extent_beside_the_resident_ones(void)
{
    duneos_exec_pool_t p;
    size_t shell, btn, battery, launcher, free_cmd, wifi, cmd, bala;
    duneos_exec_pool_init(&p, IRAM_ONLY);
    CHECK_INT(place(&p, SHELL, KEEP, &shell), 0);
    CHECK_INT(place(&p, BTN, KEEP, &btn), 0);
    CHECK_INT(place(&p, BATTERY, KEEP, &battery), 0);
    CHECK_INT(place(&p, LAUNCHER, KEEP, &launcher), 0);
    CHECK_INT(place(&p, 1020, KEEP, &free_cmd), 0);
    CHECK_INT(duneos_exec_pool_in_range2(&p, free_cmd), 0);
    CHECK_INT(place(&p, WIFI, KEEP, &wifi), 0);
    CHECK_INT(duneos_exec_pool_in_range2(&p, wifi), 1);
    CHECK_INT(duneos_exec_pool_free(&p, free_cmd, 1020), 0);
    CHECK_INT(duneos_exec_pool_free(&p, launcher, LAUNCHER), 0);
    CHECK_INT(place(&p, IW, KEEP, &cmd), 0);
    CHECK_INT(duneos_exec_pool_free(&p, cmd, IW), 0);
    CHECK_INT(place(&p, BALA, KEEP, &bala), 0);
    CHECK_INT(duneos_exec_pool_in_range2(&p, bala), 0);
    CHECK(duneos_exec_pool_range_size(&p, 2) <= BOUND);
}

static void test_the_boot_set_holds_nothing_in_the_overflow(void)
{
    duneos_exec_pool_t p;
    size_t shell, btn, battery, launcher, cmd;
    duneos_exec_pool_init(&p, IRAM_ONLY);
    CHECK_INT(place(&p, SHELL, KEEP, &shell), 0);
    CHECK_INT(place(&p, BTN, KEEP, &btn), 0);
    CHECK_INT(place(&p, BATTERY, KEEP, &battery), 0);
    CHECK_INT(place(&p, LAUNCHER, KEEP, &launcher), 0);
    CHECK_INT(place(&p, 1020, KEEP, &cmd), 0);
    CHECK_INT(duneos_exec_pool_range_size(&p, 2), 0);
    CHECK_INT(duneos_exec_pool_used(&p), SHELL + BTN + BATTERY + LAUNCHER + 1020);
}

static void test_without_a_kept_extent_the_same_loads_leave_the_biggest_app_no_room(void)
{
    duneos_exec_pool_t p;
    size_t shell, btn, battery, launcher, wifi, bala;
    duneos_exec_pool_init(&p, IRAM_ONLY);
    CHECK_INT(place(&p, SHELL, 0, &shell), 0);
    CHECK_INT(place(&p, BTN, 0, &btn), 0);
    CHECK_INT(place(&p, BATTERY, 0, &battery), 0);
    CHECK_INT(place(&p, LAUNCHER, 0, &launcher), 0);
    CHECK_INT(place(&p, WIFI, 0, &wifi), 0);
    CHECK_INT(duneos_exec_pool_free(&p, launcher, LAUNCHER), 0);
    CHECK_INT(duneos_exec_pool_in_range2(&p, wifi), 0);
    CHECK_INT(place(&p, BALA, 0, &bala), -ENOMEM);
}

static void test_a_pool_with_no_iram_only_part_is_served_by_the_overflow(void)
{
    duneos_exec_pool_t p;
    size_t a, b;
    void *mem;
    duneos_exec_pool_init(&p, 0);
    CHECK_INT(place(&p, 5000, 0, &a), 0);
    CHECK_INT(duneos_exec_pool_in_range2(&p, a), 1);
    CHECK_INT(place(&p, 6000, 0, &b), 0);
    CHECK_INT(duneos_exec_pool_range_used(&p, 2), 11000);
    CHECK_INT(place(&p, BOUND + 4, 0, &b), -ENOMEM);
    CHECK_INT(duneos_exec_pool_free(&p, a, 5000), 0);
    CHECK_INT(duneos_exec_pool_free(&p, b, 6000), 0);
    CHECK_INT(duneos_exec_pool_drop_free_range(&p, &mem), 0);
    CHECK_INT(duneos_exec_pool_drop_free_range(&p, &mem), 0);
    CHECK_INT(duneos_exec_pool_drop_free_range(&p, &mem), -ENOENT);
}

static void test_the_overflow_never_holds_more_than_its_bound(void)
{
    duneos_exec_pool_t p;
    size_t a, b, c, d;
    duneos_exec_pool_init(&p, 2000);
    CHECK_INT(place(&p, 9000, 0, &a), 0);
    CHECK_INT(p.size2, 9000);
    CHECK_INT(place(&p, 4000, 0, &b), -ENOMEM);
    CHECK_INT(place(&p, 3000, 0, &b), 0);
    CHECK_INT(p.size2, 12000);
    CHECK_INT(duneos_exec_pool_place(&p, 288, BOUND, 0, &c), 0);
    CHECK_INT(duneos_exec_pool_in_range2(&p, c), 0);
    CHECK_INT(place(&p, 1800, 0, &d), -ENOMEM);
    CHECK_INT(duneos_exec_pool_range_used(&p, 2), 12000);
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
    test_the_slots_are_bounded();
    test_ranges_are_released_when_their_last_block_is_freed();
    test_spill_first_only_for_an_app_that_would_break_the_kept_extent();
    test_the_biggest_app_finds_one_whole_extent_beside_the_resident_ones();
    test_without_a_kept_extent_the_same_loads_leave_the_biggest_app_no_room();
    test_a_pool_with_no_iram_only_part_is_served_by_the_overflow();
    test_the_boot_set_holds_nothing_in_the_overflow();
    test_the_overflow_never_holds_more_than_its_bound();
    return t_report("test_exec_pool");
}
