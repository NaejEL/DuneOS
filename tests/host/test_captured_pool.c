/*
 * kernel/duneos_kernel/src/captured_pool.c — lending the captured pool to the
 * host slot and taking it back (TLSF-02), with app_heap.c classifying against
 * whatever the slot holds, both compiled from the shipped source.
 */

#include <errno.h>
#include <stdint.h>

#include "duneos/app_heap.h"
#include "duneos/captured_pool.h"
#include "tassert.h"

#define ARENA_BASE  0x3FC90000u
#define ARENA_SIZE  0x10000u
#define CAP_BASE    (ARENA_BASE + 0x1000u)
#define CAP_SIZE    8192u
#define KERNEL_PTR  0x3FCE0000u

static int g_pool_marker, g_slot_marker, g_other_slot;

static duneos_cappool_t make_cappool(void)
{
    duneos_cappool_t c = {0};
    c.pool.handle     = &g_pool_marker;
    c.pool.buf        = (uint8_t *)(uintptr_t)CAP_BASE;
    c.pool.size       = CAP_SIZE;
    c.pool.free_empty = 7000;
    return c;
}

static duneos_heap_binding_t shell_slot(void)
{
    duneos_heap_binding_t b = {0};
    return b;
}

static duneos_ptr_class_t classify(const duneos_heap_binding_t *b, uintptr_t p)
{
    duneos_mem_range_t pool  = { (uintptr_t)b->buf, b->size };
    duneos_mem_range_t arena = { ARENA_BASE, ARENA_SIZE };
    return duneos_app_heap_classify((const void *)p, pool, b->handle != NULL, arena);
}

static void test_captured_alloc_is_classified_in_pool(void)
{
    duneos_cappool_t      c = make_cappool();
    duneos_heap_binding_t s = shell_slot();
    CHECK_INT(duneos_cappool_lend(&c, &g_slot_marker, &s), 0);
    CHECK(s.handle == &g_pool_marker);
    CHECK_INT(classify(&s, CAP_BASE + 64), DUNEOS_PTR_POOL);
    CHECK_INT(classify(&s, CAP_BASE + CAP_SIZE - 1), DUNEOS_PTR_POOL);
    CHECK(duneos_app_alloc_route(DUNEOS_OWNER_LIVE, s.handle != NULL) == DUNEOS_ALLOC_POOL);
}

static void test_captured_pointer_never_reaches_kernel_heap_after_run(void)
{
    duneos_cappool_t      c = make_cappool();
    duneos_heap_binding_t s = shell_slot();
    CHECK_INT(duneos_cappool_lend(&c, &g_slot_marker, &s), 0);
    CHECK(duneos_cappool_take_back(&c, &g_slot_marker, &s));
    /* The block is in the arena and in no live pool: ORPHAN, never GENERAL. */
    CHECK_INT(classify(&s, CAP_BASE + 64), DUNEOS_PTR_ORPHAN);
}

static void test_shell_allocation_outside_a_run_is_unaffected(void)
{
    duneos_cappool_t      c = make_cappool();
    duneos_heap_binding_t s = shell_slot();
    CHECK_INT(classify(&s, KERNEL_PTR), DUNEOS_PTR_GENERAL);
    CHECK(duneos_app_alloc_route(DUNEOS_OWNER_LIVE, s.handle != NULL) == DUNEOS_ALLOC_GENERAL);
    CHECK_INT(duneos_cappool_lend(&c, &g_slot_marker, &s), 0);
    CHECK(duneos_cappool_take_back(&c, &g_slot_marker, &s));
    CHECK_INT(classify(&s, KERNEL_PTR), DUNEOS_PTR_GENERAL);
    CHECK(duneos_app_alloc_route(DUNEOS_OWNER_LIVE, s.handle != NULL) == DUNEOS_ALLOC_GENERAL);
}

static void test_take_back_restores_the_slots_own_pool(void)
{
    duneos_cappool_t      c = make_cappool();
    duneos_heap_binding_t s = { &g_slot_marker, (uint8_t *)(uintptr_t)(ARENA_BASE + 0x8000u),
                                4096, 3900 };
    duneos_heap_binding_t before = s;
    CHECK_INT(duneos_cappool_lend(&c, &g_slot_marker, &s), 0);
    CHECK(duneos_cappool_take_back(&c, &g_slot_marker, &s));
    CHECK(s.handle == before.handle);
    CHECK(s.buf == before.buf);
    CHECK_INT((int)s.size, (int)before.size);
    CHECK_INT((int)s.free_empty, (int)before.free_empty);
}

static void test_lend_without_pool_leaves_slot_alone(void)
{
    duneos_cappool_t      c = {0};
    duneos_heap_binding_t s = shell_slot();
    CHECK_INT(duneos_cappool_lend(&c, &g_slot_marker, &s), -ENOMEM);
    CHECK(s.handle == NULL);
    CHECK(!duneos_cappool_take_back(&c, &g_slot_marker, &s));
}

static void test_second_lend_is_refused(void)
{
    duneos_cappool_t      c = make_cappool();
    duneos_heap_binding_t s = shell_slot();
    duneos_heap_binding_t o = shell_slot();
    CHECK_INT(duneos_cappool_lend(&c, &g_slot_marker, &s), 0);
    CHECK_INT(duneos_cappool_lend(&c, &g_other_slot, &o), -EBUSY);
    CHECK(o.handle == NULL);
}

static void test_take_back_by_another_slot_is_refused(void)
{
    duneos_cappool_t      c = make_cappool();
    duneos_heap_binding_t s = shell_slot();
    duneos_heap_binding_t o = shell_slot();
    CHECK_INT(duneos_cappool_lend(&c, &g_slot_marker, &s), 0);
    CHECK(!duneos_cappool_take_back(&c, &g_other_slot, &o));
    CHECK(s.handle == &g_pool_marker);
}

static void test_take_back_twice_and_relend(void)
{
    duneos_cappool_t      c = make_cappool();
    duneos_heap_binding_t s = shell_slot();
    CHECK_INT(duneos_cappool_lend(&c, &g_slot_marker, &s), 0);
    CHECK(duneos_cappool_take_back(&c, &g_slot_marker, &s));
    CHECK(!duneos_cappool_take_back(&c, &g_slot_marker, &s));
    duneos_cappool_release(&c);
    CHECK_INT(duneos_cappool_lend(&c, &g_slot_marker, &s), 0);
    CHECK(s.handle == &g_pool_marker);
}

static void test_pool_cannot_be_lent_before_it_is_released(void)
{
    duneos_cappool_t      c = make_cappool();
    duneos_heap_binding_t s = shell_slot();
    duneos_heap_binding_t o = shell_slot();
    CHECK_INT(duneos_cappool_lend(&c, &g_slot_marker, &s), 0);
    CHECK(duneos_cappool_take_back(&c, &g_slot_marker, &s));
    CHECK_INT(duneos_cappool_lend(&c, &g_other_slot, &o), -EBUSY);
    CHECK(o.handle == NULL);
    duneos_cappool_release(&c);
    CHECK_INT(duneos_cappool_lend(&c, &g_other_slot, &o), 0);
}

#define PSRAM_POOL_BASE 0x3C110000u
#define PSRAM_POOL_SIZE 32768u

static duneos_ptr_class_t classify_noarena(const duneos_heap_binding_t *b, uintptr_t p)
{
    duneos_mem_range_t pool  = { (uintptr_t)b->buf, b->size };
    duneos_mem_range_t arena = { 0, 0 };
    duneos_mem_range_t cap   = { PSRAM_POOL_BASE, PSRAM_POOL_SIZE };
    return duneos_app_heap_classify_cap((const void *)p, pool, b->handle != NULL, arena, cap);
}

static duneos_ptr_class_t classify_unowned_noarena(uintptr_t p)
{
    duneos_mem_range_t none  = { 0, 0 };
    duneos_mem_range_t cap   = { PSRAM_POOL_BASE, PSRAM_POOL_SIZE };
    return duneos_app_heap_classify_cap((const void *)p, none, false, none, cap);
}

static void test_cappool_source_selection(void)
{
    const size_t want = 8192;
    CHECK_INT(duneos_cappool_source(false, 4 * want, want), DUNEOS_CAPPOOL_ARENA);
    CHECK_INT(duneos_cappool_source(false, 96 * 1024, want), DUNEOS_CAPPOOL_ARENA);
    CHECK_INT(duneos_cappool_source(false, 4 * want - 1, want), DUNEOS_CAPPOOL_NONE);
    CHECK_INT(duneos_cappool_source(false, 0, want), DUNEOS_CAPPOOL_NONE);
    CHECK_INT(duneos_cappool_source(true, 0, want), DUNEOS_CAPPOOL_EXTERNAL);
    CHECK_INT(duneos_cappool_source(true, 96 * 1024, want), DUNEOS_CAPPOOL_EXTERNAL);
    CHECK_INT(duneos_cappool_source(false, 96 * 1024, 0), DUNEOS_CAPPOOL_NONE);
    CHECK_INT(duneos_cappool_source(true, 0, 0), DUNEOS_CAPPOOL_NONE);
}

static void test_psram_pool_without_an_arena_classifies_orphan_after_the_run(void)
{
    duneos_cappool_t c = {0};
    c.pool.handle     = &g_pool_marker;
    c.pool.buf        = (uint8_t *)(uintptr_t)PSRAM_POOL_BASE;
    c.pool.size       = PSRAM_POOL_SIZE;
    c.pool.free_empty = 30000;
    duneos_heap_binding_t s = shell_slot();
    uintptr_t inside  = PSRAM_POOL_BASE + 100;
    uintptr_t outside = PSRAM_POOL_BASE + PSRAM_POOL_SIZE + 0x1000u;

    CHECK_INT(duneos_cappool_lend(&c, &g_slot_marker, &s), 0);
    CHECK_INT(classify_noarena(&s, inside), DUNEOS_PTR_POOL);
    CHECK_INT(classify_noarena(&s, outside), DUNEOS_PTR_GENERAL);

    CHECK(duneos_cappool_take_back(&c, &g_slot_marker, &s));
    CHECK_INT(classify_noarena(&s, inside), DUNEOS_PTR_ORPHAN);
    CHECK_INT(classify_unowned_noarena(inside), DUNEOS_PTR_ORPHAN);
    CHECK_INT(classify_noarena(&s, outside), DUNEOS_PTR_GENERAL);
    CHECK_INT(classify_unowned_noarena(outside), DUNEOS_PTR_GENERAL);
}

int main(void)
{
    test_cappool_source_selection();
    test_psram_pool_without_an_arena_classifies_orphan_after_the_run();
    test_captured_alloc_is_classified_in_pool();
    test_captured_pointer_never_reaches_kernel_heap_after_run();
    test_shell_allocation_outside_a_run_is_unaffected();
    test_take_back_restores_the_slots_own_pool();
    test_lend_without_pool_leaves_slot_alone();
    test_second_lend_is_refused();
    test_take_back_by_another_slot_is_refused();
    test_take_back_twice_and_relend();
    test_pool_cannot_be_lent_before_it_is_released();
    return t_report("test_captured_pool");
}
