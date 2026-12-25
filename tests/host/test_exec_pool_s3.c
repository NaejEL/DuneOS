/*
 * The ESP32-S3's exec pool with an overflow range (EXEC-OVERFLOW-S3): the fixed pool is the first range,
 * one range of the heap sized to the load is the second, compiled from the shipped source with two
 * range slots as the loader's CMakeLists.txt sets them for that chip. The loader's take is the function
 * under test (duneos_exec_pool_take_lending), driven with a fake heap.
 */

#include <errno.h>
#include <stddef.h>
#include <stdint.h>

#include "duneos/exec_pool.h"
#include "tassert.h"

#define POOL      61440u
#define BOUND     32768u
#define USB_SHELL 23108u
#define LAUNCHER  27636u
#define SETTINGS  28936u
#define WPA       8128u
#define SMALL     3620u

static int blk_a, blk_b;

/* A fake heap behind the loader's own take (duneos_exec_pool_take_lending): the admission, the
 * block-window check and the release are the shipped functions, the heap is a number. */
static size_t  g_heap_free = 1000000u, g_floor = 0, g_short = 0;
static uintptr_t g_lo, g_hi;
static void   *g_mem;
static int     g_released, g_opened;
static duneos_exec_pool_t *g_pool;

static int open_cb(void *ctx, size_t need)
{
    (void)ctx;
    if (duneos_exec_overflow_admit(g_heap_free, need, g_floor) != 0) return -ENOMEM;
    if (duneos_exec_overflow_block_ok((uintptr_t)g_mem, need, g_lo, g_hi) != 0) return -ENOMEM;
    size_t base;
    g_opened++;
    return duneos_exec_pool_add_range(g_pool, need - g_short, g_mem, &base);
}

static void release_cb(void *ctx)
{
    void *m;
    (void)ctx;
    while (duneos_exec_pool_drop_free_range(g_pool, &m) == 0) g_released++;
}

static int take(duneos_exec_pool_t *p, size_t len, size_t *off, void *mem)
{
    static const duneos_exec_overflow_ops_t ops = { open_cb, release_cb, NULL };
    g_pool = p;
    g_mem = mem;
    g_lo = (uintptr_t)mem;
    g_hi = (uintptr_t)mem + 4u * 1024u * 1024u;
    return duneos_exec_pool_take_lending(p, len, BOUND, &ops, off);
}

static void give(duneos_exec_pool_t *p, size_t off, size_t len)
{
    void *mem;
    CHECK_INT(duneos_exec_pool_free(p, off, len), 0);
    while (duneos_exec_pool_drop_free_range(p, &mem) == 0) { }
}

static void test_settings_goes_to_the_overflow_when_the_pool_has_no_extent_for_it(void)
{
    duneos_exec_pool_t p;
    size_t shell, launcher, wpa, settings;
    duneos_exec_pool_init(&p, POOL);
    CHECK_INT(take(&p, USB_SHELL, &shell, &blk_a), 0);
    CHECK_INT(take(&p, LAUNCHER, &launcher, &blk_a), 0);
    CHECK_INT(take(&p, WPA, &wpa, &blk_a), 0);
    CHECK_INT(duneos_exec_pool_range_size(&p, 2), 0);
    CHECK_INT(take(&p, SETTINGS, &settings, &blk_b), 0);
    CHECK(duneos_exec_pool_in_range2(&p, settings));
    CHECK_INT(duneos_exec_pool_range_size(&p, 2), SETTINGS);
    CHECK_INT(duneos_exec_pool_used(&p), USB_SHELL + LAUNCHER + WPA + SETTINGS);
}

static void test_a_small_app_never_goes_to_the_overflow_while_the_pool_has_room(void)
{
    duneos_exec_pool_t p;
    size_t a, b, s;
    duneos_exec_pool_init(&p, POOL);
    CHECK_INT(take(&p, USB_SHELL, &a, &blk_a), 0);
    CHECK_INT(take(&p, LAUNCHER, &b, &blk_a), 0);
    CHECK_INT(take(&p, SMALL, &s, &blk_b), 0);
    CHECK(!duneos_exec_pool_in_range2(&p, s));
    CHECK_INT(duneos_exec_pool_range_size(&p, 2), 0);
}

static void test_the_overflow_is_given_back_to_the_byte_and_the_bound_holds(void)
{
    duneos_exec_pool_t p;
    size_t shell, launcher, wpa, settings, second;
    duneos_exec_pool_init(&p, POOL);
    CHECK_INT(take(&p, USB_SHELL, &shell, &blk_a), 0);
    CHECK_INT(take(&p, LAUNCHER, &launcher, &blk_a), 0);
    CHECK_INT(take(&p, WPA, &wpa, &blk_a), 0);
    CHECK_INT(take(&p, SETTINGS, &settings, &blk_b), 0);
    /* The bound is for all ranges together: 28936 B held leave 3832 B, WPA does not fit. */
    CHECK_INT(take(&p, WPA, &second, &blk_b), -ENOMEM);
    give(&p, settings, SETTINGS);
    CHECK_INT(duneos_exec_pool_range_size(&p, 2), 0);
    CHECK_INT(p.size2, 0);
    CHECK_INT(duneos_exec_pool_used(&p), USB_SHELL + LAUNCHER + WPA);
}

static void test_twenty_load_unload_cycles_leave_the_pool_as_it_was(void)
{
    duneos_exec_pool_t p;
    size_t shell, launcher, wpa, settings;
    duneos_exec_pool_init(&p, POOL);
    CHECK_INT(take(&p, USB_SHELL, &shell, &blk_a), 0);
    CHECK_INT(take(&p, LAUNCHER, &launcher, &blk_a), 0);
    CHECK_INT(take(&p, WPA, &wpa, &blk_a), 0);
    size_t used = duneos_exec_pool_used(&p), free0 = duneos_exec_pool_free_bytes(&p);
    for (int i = 0; i < 20; i++) {
        CHECK_INT(take(&p, SETTINGS, &settings, &blk_b), 0);
        CHECK(duneos_exec_pool_in_range2(&p, settings));
        give(&p, settings, SETTINGS);
        CHECK_INT(p.nover, 0);
        CHECK_INT(duneos_exec_pool_used(&p), used);
        CHECK_INT(duneos_exec_pool_free_bytes(&p), free0);
    }
}

static void test_an_app_over_the_bound_is_refused(void)
{
    duneos_exec_pool_t p;
    size_t off;
    duneos_exec_pool_init(&p, POOL);
    CHECK_INT(take(&p, POOL, &off, &blk_a), 0);
    CHECK_INT(take(&p, BOUND + 4u, &off, &blk_b), -ENOMEM);
    CHECK_INT(take(&p, BOUND, &off, &blk_b), 0);
    CHECK_INT(duneos_exec_pool_range_size(&p, 2), BOUND);
}

static void test_the_second_range_slot_serves_two_loads(void)
{
    duneos_exec_pool_t p;
    size_t off, a, b, c;
    duneos_exec_pool_init(&p, POOL);
    CHECK_INT(take(&p, POOL, &off, &blk_a), 0);
    CHECK_INT(take(&p, 12000, &a, &blk_a), 0);
    CHECK_INT(take(&p, 12000, &b, &blk_b), 0);
    CHECK_INT(p.nover, 2);
    CHECK_INT(take(&p, 4000, &c, &blk_b), -ENOMEM);
    give(&p, a, 12000);
    CHECK_INT(p.nover, 1);
}

static void test_a_refusal_by_the_floor_holds_nothing(void)
{
    duneos_exec_pool_t p;
    size_t off, shell, launcher, wpa;
    duneos_exec_pool_init(&p, POOL);
    CHECK_INT(take(&p, USB_SHELL, &shell, &blk_a), 0);
    CHECK_INT(take(&p, LAUNCHER, &launcher, &blk_a), 0);
    CHECK_INT(take(&p, WPA, &wpa, &blk_a), 0);
    g_heap_free = SETTINGS + 44144u - 4u;
    g_floor = 44144u;
    CHECK_INT(take(&p, SETTINGS, &off, &blk_b), -ENOMEM);
    CHECK_INT(p.nover, 0);
    CHECK_INT(duneos_exec_pool_range_size(&p, 2), 0);
    g_heap_free = SETTINGS + 44144u;
    CHECK_INT(take(&p, SETTINGS, &off, &blk_b), 0);
    g_heap_free = 1000000u;
    g_floor = 0;
}

static void test_the_floor_is_exact(void)
{
    CHECK_INT(duneos_exec_overflow_admit(10000, 4000, 6000), 0);
    CHECK_INT(duneos_exec_overflow_admit(9999, 4000, 6000), -ENOMEM);
    CHECK_INT(duneos_exec_overflow_admit(3999, 4000, 0), -ENOMEM);
}

static void test_a_block_outside_the_window_is_refused_and_nothing_is_held(void)
{
    duneos_exec_pool_t p;
    size_t off, a;
    duneos_exec_pool_init(&p, POOL);
    CHECK_INT(take(&p, POOL, &a, &blk_a), 0);
    CHECK_INT(duneos_exec_overflow_block_ok(0x600fe000u, 4096, 0x40370000u, 0x403e0000u), -EFAULT);
    CHECK_INT(duneos_exec_overflow_block_ok(0x403dffffu, 4, 0x40370000u, 0x403e0000u), -EFAULT);
    CHECK_INT(duneos_exec_overflow_block_ok(0x40370000u, 4096, 0x40370000u, 0x403e0000u), 0);
    g_lo = 1;
    g_hi = 2;
    g_mem = &blk_b;
    static const duneos_exec_overflow_ops_t ops = { open_cb, release_cb, NULL };
    g_pool = &p;
    CHECK_INT(duneos_exec_pool_take_lending(&p, 8000, BOUND, &ops, &off), -ENOMEM);
    CHECK_INT(p.nover, 0);
}

static void test_an_open_that_does_not_serve_the_load_is_released(void)
{
    duneos_exec_pool_t p;
    size_t off, a;
    duneos_exec_pool_init(&p, POOL);
    CHECK_INT(take(&p, POOL, &a, &blk_a), 0);
    g_short = 8;
    g_released = 0;
    CHECK_INT(take(&p, 8000, &off, &blk_b), -ENOMEM);
    CHECK_INT(g_released, 1);
    CHECK_INT(p.nover, 0);
    g_short = 0;
}

int main(void)
{
    test_settings_goes_to_the_overflow_when_the_pool_has_no_extent_for_it();
    test_a_small_app_never_goes_to_the_overflow_while_the_pool_has_room();
    test_the_overflow_is_given_back_to_the_byte_and_the_bound_holds();
    test_twenty_load_unload_cycles_leave_the_pool_as_it_was();
    test_an_app_over_the_bound_is_refused();
    test_the_second_range_slot_serves_two_loads();
    test_a_refusal_by_the_floor_holds_nothing();
    test_the_floor_is_exact();
    test_a_block_outside_the_window_is_refused_and_nothing_is_held();
    test_an_open_that_does_not_serve_the_load_is_released();
    return t_report("test_exec_pool_s3");
}
