/*
 * kernel/duneos_kernel/src/app_heap.c — which heap an app's malloc/free/realloc
 * belongs to (TLSF-01), compiled from the shipped source.
 */

#include <errno.h>
#include <stdint.h>

#include "duneos/app_heap.h"
#include "tassert.h"

/* Laid out the way the CardPuter lays them out: the pool is carved from the
 * arena, and the arena is one block of the kernel heap. */
#define ARENA_BASE  0x3FC90000u
#define ARENA_SIZE  0x18000u
#define POOL_BASE   (ARENA_BASE + 0x2000u)
#define POOL_SIZE   4096u

static const duneos_mem_range_t k_arena = { ARENA_BASE, ARENA_SIZE };
static const duneos_mem_range_t k_pool  = { POOL_BASE, POOL_SIZE };
static const duneos_mem_range_t k_none  = { 0, 0 };

static duneos_ptr_class_t classify(uintptr_t p, bool live)
{
    return duneos_app_heap_classify((const void *)p, k_pool, live, k_arena);
}

static void test_pool_first_byte_is_pool(void)
{
    CHECK_INT(classify(POOL_BASE, true), DUNEOS_PTR_POOL);
}

static void test_pool_last_byte_is_pool(void)
{
    CHECK_INT(classify(POOL_BASE + POOL_SIZE - 1u, true), DUNEOS_PTR_POOL);
}

static void test_pool_end_is_not_pool(void)
{
    CHECK(classify(POOL_BASE + POOL_SIZE, true) != DUNEOS_PTR_POOL);
    /* Still inside the arena, so not the kernel heap either. */
    CHECK_INT(classify(POOL_BASE + POOL_SIZE, true), DUNEOS_PTR_ORPHAN);
}

static void test_byte_before_pool_is_not_pool(void)
{
    CHECK_INT(classify(POOL_BASE - 1u, true), DUNEOS_PTR_ORPHAN);
}

static void test_arena_outside_every_live_pool_is_orphan(void)
{
    CHECK_INT(classify(ARENA_BASE, true), DUNEOS_PTR_ORPHAN);
    CHECK_INT(classify(ARENA_BASE + ARENA_SIZE - 1u, true), DUNEOS_PTR_ORPHAN);
    CHECK_INT(classify(ARENA_BASE + 0x10000u, false), DUNEOS_PTR_ORPHAN);
    /* A caller with no pool at all, such as a task no app owns. */
    CHECK_INT(duneos_app_heap_classify((const void *)(uintptr_t)(ARENA_BASE + 8u),
                                       k_none, false, k_arena),
              DUNEOS_PTR_ORPHAN);
}

static void test_outside_arena_is_general(void)
{
    CHECK_INT(classify(ARENA_BASE + ARENA_SIZE, true), DUNEOS_PTR_GENERAL);
    CHECK_INT(classify(ARENA_BASE - 1u, true), DUNEOS_PTR_GENERAL);
    CHECK_INT(classify(0x3FCE0000u, true), DUNEOS_PTR_GENERAL);
    CHECK_INT(duneos_app_heap_classify((const void *)(uintptr_t)0x3FCE0000u,
                                       k_none, false, k_none),
              DUNEOS_PTR_GENERAL);
}

static void test_null_is_noop(void)
{
    CHECK_INT(classify(0, true), DUNEOS_PTR_NOOP);
    CHECK_INT(classify(0, false), DUNEOS_PTR_NOOP);
}

static void test_dead_pool_is_orphan(void)
{
    CHECK_INT(classify(POOL_BASE, false), DUNEOS_PTR_ORPHAN);
    CHECK_INT(classify(POOL_BASE + POOL_SIZE - 1u, false), DUNEOS_PTR_ORPHAN);
}

/* The pool-alloc fallback put the pool in the kernel heap, outside the arena:
 * only the owner's own record still names it once the owner is gone. */
static void test_dead_pool_outside_arena_is_orphan(void)
{
    duneos_mem_range_t pool = { 0x3FCD0000u, POOL_SIZE };
    CHECK_INT(duneos_app_heap_classify((const void *)(uintptr_t)0x3FCD0010u,
                                       pool, false, k_arena),
              DUNEOS_PTR_ORPHAN);
    CHECK_INT(duneos_app_heap_classify((const void *)(uintptr_t)0x3FCD0010u,
                                       pool, true, k_arena),
              DUNEOS_PTR_POOL);
}

static void test_owner_generation_mismatch_is_gone(void)
{
    CHECK_INT(duneos_app_owner_resolve(true, 7, true, true, 8, true), DUNEOS_OWNER_GONE);
    CHECK_INT(duneos_app_owner_resolve(true, 7, false, true, 8, false), DUNEOS_OWNER_GONE);
}

static void test_owner_resolution(void)
{
    CHECK_INT(duneos_app_owner_resolve(false, 0, false, false, 0, false), DUNEOS_OWNER_NONE);
    CHECK_INT(duneos_app_owner_resolve(true, 7, true, true, 7, true), DUNEOS_OWNER_LIVE);
    CHECK_INT(duneos_app_owner_resolve(true, 7, false, true, 7, false), DUNEOS_OWNER_LIVE);
    /* Reaped, not yet relaunched: the generation has not moved. */
    CHECK_INT(duneos_app_owner_resolve(true, 7, true, false, 7, false), DUNEOS_OWNER_GONE);
    /* Same, for an owner that never had a pool: only `active` tells it is gone,
     * and its thread must not go on allocating from the kernel heap. */
    CHECK_INT(duneos_app_owner_resolve(true, 7, false, false, 7, false), DUNEOS_OWNER_GONE);
    /* Relaunch in progress: active again, generation not bumped yet, the new
     * pool not published. A pooled owner must not fall back to the kernel heap. */
    CHECK_INT(duneos_app_owner_resolve(true, 7, true, true, 7, false), DUNEOS_OWNER_GONE);
}

static void test_alloc_route(void)
{
    CHECK_INT(duneos_app_alloc_route(DUNEOS_OWNER_LIVE, true), DUNEOS_ALLOC_POOL);
    CHECK_INT(duneos_app_alloc_route(DUNEOS_OWNER_LIVE, false), DUNEOS_ALLOC_GENERAL);
    CHECK_INT(duneos_app_alloc_route(DUNEOS_OWNER_NONE, false), DUNEOS_ALLOC_GENERAL);
    CHECK_INT(duneos_app_alloc_route(DUNEOS_OWNER_GONE, true), DUNEOS_ALLOC_REFUSE);
    CHECK_INT(duneos_app_alloc_route(DUNEOS_OWNER_GONE, false), DUNEOS_ALLOC_REFUSE);
}

#define MIN_POOL 128u

static void test_declared_heap_without_a_block_refuses_the_launch(void)
{
    CHECK_INT(duneos_launch_heap_check(8192, MIN_POOL, false), -ENOMEM);
    CHECK_INT(duneos_launch_heap_check(MIN_POOL, MIN_POOL, false), -ENOMEM);
}

static void test_launch_proceeds_when_nothing_was_due_or_a_block_came(void)
{
    CHECK_INT(duneos_launch_heap_check(0, MIN_POOL, false), 0);
    CHECK_INT(duneos_launch_heap_check(MIN_POOL - 1u, MIN_POOL, false), 0);
    CHECK_INT(duneos_launch_heap_check(8192, MIN_POOL, true), 0);
}

static void test_pool_route(void)
{
    CHECK_INT(duneos_heap_pool_route(true, 49152), DUNEOS_POOL_EXTERNAL_FIRST);
    CHECK_INT(duneos_heap_pool_route(true, DUNEOS_POOL_EXTERNAL_MIN + 1u), DUNEOS_POOL_EXTERNAL_FIRST);
    CHECK_INT(duneos_heap_pool_route(true, DUNEOS_POOL_EXTERNAL_MIN), DUNEOS_POOL_ARENA_FIRST);
    CHECK_INT(duneos_heap_pool_route(true, 4096), DUNEOS_POOL_ARENA_FIRST);
    CHECK_INT(duneos_heap_pool_route(false, 49152), DUNEOS_POOL_ARENA_FIRST);
    CHECK_INT(duneos_heap_pool_route(false, 1u << 20), DUNEOS_POOL_ARENA_FIRST);
}

int main(void)
{
    test_pool_first_byte_is_pool();
    test_pool_last_byte_is_pool();
    test_pool_end_is_not_pool();
    test_byte_before_pool_is_not_pool();
    test_arena_outside_every_live_pool_is_orphan();
    test_outside_arena_is_general();
    test_null_is_noop();
    test_dead_pool_is_orphan();
    test_dead_pool_outside_arena_is_orphan();
    test_owner_generation_mismatch_is_gone();
    test_owner_resolution();
    test_alloc_route();
    test_declared_heap_without_a_block_refuses_the_launch();
    test_launch_proceeds_when_nothing_was_due_or_a_block_came();
    test_pool_route();
    return t_report("test_app_heap");
}
