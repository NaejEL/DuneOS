#include "duneos/thread_reg.h"

void duneos_thread_reg_add(duneos_thread_reg_t *r, duneos_thread_reg_node_t *n,
                           const void *slot, uint32_t gen)
{
    n->slot    = slot;
    n->gen     = gen;
    n->task    = NULL;
    n->reaping = false;
    n->exit_req = false;
    n->leaving = false;
    n->depth   = 0;
    n->activity = 0;
    n->next  = r->head;
    r->head    = n;
}

unsigned duneos_thread_reg_request_exit(duneos_thread_reg_t *r, const void *slot, uint32_t gen)
{
    unsigned asked = 0;
    for (duneos_thread_reg_node_t *n = r->head; n; n = n->next) {
        if (n->slot != slot || n->gen != gen) continue;
        __atomic_store_n(&n->exit_req, true, __ATOMIC_RELEASE);
        asked++;
    }
    return asked;
}

unsigned duneos_thread_reg_count(const duneos_thread_reg_t *r, const void *slot, uint32_t gen)
{
    unsigned count = 0;
    for (const duneos_thread_reg_node_t *n = r->head; n; n = n->next)
        if (n->slot == slot && n->gen == gen) count++;
    return count;
}

bool duneos_thread_reg_remove(duneos_thread_reg_t *r, duneos_thread_reg_node_t *n)
{
    for (duneos_thread_reg_node_t **pp = &r->head; *pp; pp = &(*pp)->next) {
        if (*pp == n) {
            *pp = n->next;
            n->next = NULL;
            return true;
        }
    }
    return false;
}

duneos_thread_reg_node_t *duneos_thread_reg_next_victim(duneos_thread_reg_t *r,
                                                        const void *slot, uint32_t gen,
                                                        unsigned *pending)
{
    duneos_thread_reg_node_t *victim = NULL;
    unsigned left = 0;
    for (duneos_thread_reg_node_t *n = r->head; n; n = n->next) {
        if (n->slot != slot || n->gen != gen) continue;
        if (!victim && n->task && !n->reaping && !n->leaving && n->depth == 0) {
            victim = n;
            n->reaping = true;
            continue;
        }
        left++;
    }
    if (pending) *pending = left;
    return victim;
}

bool duneos_thread_reg_section(duneos_thread_reg_t *r, const void *task, int delta)
{
    for (duneos_thread_reg_node_t *n = r->head; n; n = n->next) {
        if (!n->task || n->task != task) continue;
        if (delta > 0) n->depth++;
        else if (n->depth) n->depth--;
        n->activity++;
        return true;
    }
    return false;
}

bool duneos_thread_reg_progress(duneos_thread_reg_t *r, const void *task)
{
    for (duneos_thread_reg_node_t *n = r->head; n; n = n->next) {
        if (!n->task || n->task != task) continue;
        n->activity++;
        return true;
    }
    return false;
}

uint32_t duneos_thread_reg_depth(const duneos_thread_reg_t *r, const void *task)
{
    for (const duneos_thread_reg_node_t *n = r->head; n; n = n->next)
        if (n->task && n->task == task) return n->depth;
    return 0;
}

uint32_t duneos_thread_reg_activity(const duneos_thread_reg_t *r, const void *slot, uint32_t gen)
{
    uint32_t sum = 0;
    for (const duneos_thread_reg_node_t *n = r->head; n; n = n->next)
        if (n->slot == slot && n->gen == gen) sum += n->activity;
    return sum;
}

unsigned duneos_thread_reg_in_section(const duneos_thread_reg_t *r, const void *slot, uint32_t gen)
{
    unsigned count = 0;
    for (const duneos_thread_reg_node_t *n = r->head; n; n = n->next)
        if (n->slot == slot && n->gen == gen && n->depth > 0) count++;
    return count;
}

duneos_thread_reg_node_t *duneos_thread_reg_stranded(duneos_thread_reg_t *r, const void *slot,
                                                     uint32_t gen, const void *task)
{
    for (duneos_thread_reg_node_t *n = r->head; n; n = n->next)
        if (n->slot == slot && n->gen == gen && n->task == task && n->reaping) return n;
    return NULL;
}

bool duneos_thread_reg_commit_victim(duneos_thread_reg_node_t *n)
{
    if (n->depth == 0 && !n->leaving) return true;
    n->reaping = false;
    return false;
}

bool duneos_thread_reg_begin_leave(duneos_thread_reg_node_t *n)
{
    if (n->reaping) return false;
    n->leaving = true;
    return true;
}

bool duneos_thread_reg_may_unlink(duneos_thread_reg_node_t *n)
{
    if (!n->reaping) return true;
    n->leaving = true;
    return false;
}
