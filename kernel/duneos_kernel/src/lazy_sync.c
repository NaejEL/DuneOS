#include "duneos/lazy_sync.h"

duneos_lazy_node_t *duneos_lazy_reg_add(duneos_lazy_reg_t *r, duneos_lazy_node_t *n)
{
    duneos_lazy_node_t *old = duneos_lazy_reg_forget(r, n->addr);
    n->next = r->head;
    r->head = n;
    r->count++;
    return old;
}

duneos_lazy_node_t *duneos_lazy_reg_forget(duneos_lazy_reg_t *r, const void *addr)
{
    for (duneos_lazy_node_t **pp = &r->head; *pp; pp = &(*pp)->next) {
        if ((*pp)->addr == addr) {
            duneos_lazy_node_t *n = *pp;
            *pp = n->next;
            n->next = NULL;
            r->count--;
            return n;
        }
    }
    return NULL;
}

duneos_lazy_node_t *duneos_lazy_reg_take(duneos_lazy_reg_t *r, const void *slot, uint32_t gen)
{
    for (duneos_lazy_node_t **pp = &r->head; *pp; pp = &(*pp)->next) {
        if ((*pp)->slot == slot && (*pp)->gen == gen) {
            duneos_lazy_node_t *n = *pp;
            *pp = n->next;
            n->next = NULL;
            r->count--;
            return n;
        }
    }
    return NULL;
}

duneos_lazy_reap_action_t duneos_lazy_reap_action(unsigned threads_stopped)
{
    return threads_stopped ? DUNEOS_LAZY_REAP_LEAK : DUNEOS_LAZY_REAP_DESTROY;
}

bool duneos_lazy_reg_full(const duneos_lazy_reg_t *r)
{
    return r->count >= DUNEOS_LAZY_MAX;
}

bool duneos_lazy_reg_refuses(const duneos_lazy_reg_t *r, const void *addr)
{
    if (!duneos_lazy_reg_full(r)) return false;
    for (const duneos_lazy_node_t *n = r->head; n; n = n->next)
        if (n->addr == addr) return false;
    return true;
}
