#include "duneos/captured_pool.h"

#include <errno.h>

duneos_cappool_source_t duneos_cappool_source(bool psram, size_t arena_size, size_t want)
{
    if (want == 0) return DUNEOS_CAPPOOL_NONE;
    if (psram) return DUNEOS_CAPPOOL_EXTERNAL;
    if (arena_size < 4 * want) return DUNEOS_CAPPOOL_NONE;
    return DUNEOS_CAPPOOL_ARENA;
}

int duneos_cappool_lend(duneos_cappool_t *c, void *holder, duneos_heap_binding_t *slot)
{
    if (!c->pool.handle) return -ENOMEM;
    if (c->lent) return -EBUSY;
    c->saved  = *slot;
    *slot     = c->pool;
    c->holder = holder;
    c->lent   = true;
    return 0;
}

bool duneos_cappool_take_back(duneos_cappool_t *c, const void *holder,
                              duneos_heap_binding_t *slot)
{
    if (!c->lent || c->holder != holder) return false;
    *slot     = c->saved;
    c->holder = NULL;
    return true;
}

void duneos_cappool_release(duneos_cappool_t *c)
{
    c->lent = false;
}
