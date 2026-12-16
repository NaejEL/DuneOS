#include "duneos/app_heap.h"

#include <errno.h>

int duneos_launch_heap_check(size_t declared, size_t min_size, bool have_block)
{
    if (declared >= min_size && !have_block) return -ENOMEM;
    return 0;
}

static bool range_has(duneos_mem_range_t r, uintptr_t x)
{
    return x >= r.base && x - r.base < r.size;
}

duneos_ptr_class_t duneos_app_heap_classify(const void *p, duneos_mem_range_t pool,
                                            bool pool_live, duneos_mem_range_t arena)
{
    uintptr_t x = (uintptr_t)p;
    if (!p) return DUNEOS_PTR_NOOP;
    if (range_has(pool, x)) return pool_live ? DUNEOS_PTR_POOL : DUNEOS_PTR_ORPHAN;
    if (range_has(arena, x)) return DUNEOS_PTR_ORPHAN;
    return DUNEOS_PTR_GENERAL;
}

duneos_ptr_class_t duneos_app_heap_classify_cap(const void *p, duneos_mem_range_t pool,
                                                bool pool_live, duneos_mem_range_t arena,
                                                duneos_mem_range_t captured)
{
    duneos_ptr_class_t c = duneos_app_heap_classify(p, pool, pool_live, arena);
    if (c == DUNEOS_PTR_GENERAL && range_has(captured, (uintptr_t)p)) return DUNEOS_PTR_ORPHAN;
    return c;
}

duneos_owner_state_t duneos_app_owner_resolve(bool has_owner, uint32_t owner_gen,
                                              bool owner_pooled, bool slot_active,
                                              uint32_t slot_gen, bool slot_has_pool)
{
    if (!has_owner) return DUNEOS_OWNER_NONE;
    if (owner_gen != slot_gen || !slot_active) return DUNEOS_OWNER_GONE;
    if (owner_pooled && !slot_has_pool) return DUNEOS_OWNER_GONE;
    return DUNEOS_OWNER_LIVE;
}

duneos_alloc_route_t duneos_app_alloc_route(duneos_owner_state_t owner, bool slot_has_pool)
{
    if (owner == DUNEOS_OWNER_GONE) return DUNEOS_ALLOC_REFUSE;
    if (owner == DUNEOS_OWNER_LIVE && slot_has_pool) return DUNEOS_ALLOC_POOL;
    return DUNEOS_ALLOC_GENERAL;
}

duneos_pool_route_t duneos_heap_pool_route(bool psram_board, size_t size)
{
    return (psram_board && size > DUNEOS_POOL_EXTERNAL_MIN) ? DUNEOS_POOL_EXTERNAL_FIRST
                                                            : DUNEOS_POOL_ARENA_FIRST;
}
