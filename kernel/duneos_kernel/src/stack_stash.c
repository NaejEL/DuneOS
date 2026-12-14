#include "duneos/stack_stash.h"

void *duneos_stack_stash_put(duneos_stack_stash_t *s, void *ptr, size_t size)
{
    void *displaced = s->ptr;
    s->ptr  = ptr;
    s->size = ptr ? size : 0;
    return displaced;
}

void *duneos_stack_stash_take(duneos_stack_stash_t *s, size_t size)
{
    if (!s->ptr || s->size != size) return NULL;
    void *p = s->ptr;
    s->ptr  = NULL;
    s->size = 0;
    return p;
}

void *duneos_stack_stash_drain(duneos_stack_stash_t *s)
{
    void *p = s->ptr;
    s->ptr  = NULL;
    s->size = 0;
    return p;
}
