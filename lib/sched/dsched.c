/*
 * dsched.c — state, ready queues, choice of the next task, task lifecycle (ADR 086).
 * The rules this file follows are R1-R8 and I1-I6 of dsched_internal.h.
 */
#include "dsched_internal.h"

#define STACK_FILL     0xA5u
#define GUARD_WORDS    DSCHED_STACK_GUARD_WORDS
#define GUARD_MAGIC    0xDEC0DE5Au

dsched_sys_t dsched_g;

static const dsched_hooks_t no_hooks;

static void zero(void *p, size_t n)
{
    uint8_t *b = p;
    while (n--) {
        *b++ = 0;
    }
}

/* --- Lists ----------------------------------------------------------------------------------- */

void dsched_waitq_init(dsched_waitq_t *wq)
{
    dsched_list_init(&wq->head);
}

void dsched_waitq_insert_locked(dsched_waitq_t *wq, dsched_task_t *t)
{
    DSCHED_ASSERT_LOCKED();
    dsched_node_t *n = wq->head.prev;
    while (n != &wq->head && DSCHED_TASK_OF_LINK(n)->level < t->level) {
        n = n->prev;
    }
    dsched_list_add_after(n, &t->link);
}

void dsched_rq_insert_locked(dsched_task_t *t, bool front)
{
    DSCHED_ASSERT_LOCKED();
    dsched_node_t *h = &dsched_g.core[t->home].rq;
    dsched_node_t *n;
    if (front && t->policy != DSCHED_ORDINARY) {
        n = h->next;
        while (n != h && DSCHED_TASK_OF_LINK(n)->level > t->level) {
            n = n->next;
        }
        n = n->prev;
    } else if (h->next != h && DSCHED_TASK_OF_LINK(h->next)->level < t->level) {
        n = h;
    } else {
        n = h->prev;
        while (n != h) {
            const dsched_task_t *p = DSCHED_TASK_OF_LINK(n);
            if (p->level > t->level) {
                break;
            }
            if (p->level == t->level &&
                !(t->policy == DSCHED_ORDINARY && p->policy == DSCHED_ORDINARY && dsched_class_before(t, p))) {
                break;
            }
            n = n->prev;
        }
    }
    dsched_list_add_after(n, &t->link);
    dsched_class_enqueued_locked(t);
}

void dsched_rq_remove_locked(dsched_task_t *t)
{
    DSCHED_ASSERT_LOCKED();
    dsched_core_t *k = &dsched_g.core[t->home];
    if (k->dem_cur == &t->link) {
        k->dem_cur = t->link.next;
    }
    dsched_list_remove(&t->link);
}

/* --- Who must switch ------------------------------------------------------------------------- */

static inline dsched_task_t *rq_head(const dsched_core_t *k)
{
    return DSCHED_TASK_OF_LINK(k->rq.next);
}

/* A core's idle task is not queued while it runs, so the queue can be empty. */
static inline uint8_t rq_head_level(const dsched_core_t *k)
{
    return k->rq.next == &k->rq ? 0u : rq_head(k)->level;
}

static inline bool rq_head_is_idle_or_none(const dsched_core_t *k)
{
    return k->rq.next == &k->rq || (rq_head(k)->flags & DSCHED_TF_IDLE) != 0u;
}

/* A task of level `t->level` that core c's current task shares the core with: one in its own queue, and,
 * for a stolen task, one "any" task of another core's queue. The second is how a stolen task gives way to its
 * equals and to a higher "any" task, which no queue of this core holds. */
static bool has_peer_locked(unsigned c, const dsched_task_t *t)
{
    const dsched_core_t *k = &dsched_g.core[c];
    if (rq_head_level(k) == t->level) {
        return true;
    }
#if DSCHED_NUM_CORES > 1
    return k->stolen && dsched_place_steal_level_locked(c) == t->level;
#else
    return false;
#endif
}

bool dsched_needs_switch_locked(unsigned c)
{
    DSCHED_ASSERT_LOCKED();
    const dsched_core_t *k = &dsched_g.core[c];
    const dsched_task_t *t = k->cur;
    if (!k->started || t == NULL) {
        return false;
    }
    if (t->state != DSCHED_ST_READY) {
        return true;
    }
    if (rq_head_level(k) > (k->stolen ? 0u : t->level)) {
        return true;
    }
#if DSCHED_NUM_CORES > 1
    if (k->stolen && dsched_place_steal_level_locked(c) > t->level) {
        return true;
    }
    if ((t->flags & DSCHED_TF_IDLE) && rq_head_is_idle_or_none(k) && dsched_place_stealable_locked(c)) {
        return true;
    }
#endif
    return false;
}

/* slice_left is one byte of DSCHED_SLICE_UNIT_US: a longer slice would be cut short when a task is preempted. */
_Static_assert(DSCHED_SLICE_US <= 255u * DSCHED_SLICE_UNIT_US, "DSCHED_SLICE_US does not fit the slice_left byte");

/* What is left of a slice that ends at `end`, in whole DSCHED_SLICE_UNIT_US, rounded down: 0 means it has
 * ended. Rounded up, a task that a preemptor interrupts every few microseconds would get back more than it
 * spent, and its equals would never run. */
static uint8_t slice_units(uint64_t end, uint64_t now)
{
    uint64_t units = end > now ? (end - now) / DSCHED_SLICE_UNIT_US : 0u;
    return units > 255u ? 255u : (uint8_t)units;
}

void dsched_slice_update_locked(unsigned c, uint64_t now)
{
    DSCHED_ASSERT_LOCKED();
    dsched_core_t *k = &dsched_g.core[c];
    dsched_task_t *t = k->cur;
    bool want = t != NULL && t->state == DSCHED_ST_READY && t->level > 0u && t->policy != DSCHED_FIFO &&
                has_peer_locked(c, t);
    if (!want) {
        if (t != NULL) {
            /* A task that is preempted keeps what is left; one that blocks, stops or loses its peer
             * while READY does too, but a blocked task starts its next slice whole. */
            if (t->state != DSCHED_ST_READY) {
                t->slice_left = 0u;
            } else if (k->slice_end != UINT64_MAX) {
                t->slice_left = slice_units(k->slice_end, now);
                if (t->slice_left == 0u) {
                    t->flags = (uint8_t)(t->flags | DSCHED_TF_TAIL);
                }
            }
        }
        k->slice_end = UINT64_MAX;
    } else if (k->slice_end == UINT64_MAX) {
        uint64_t left = t->slice_left != 0u ? (uint64_t)t->slice_left * DSCHED_SLICE_UNIT_US : DSCHED_SLICE_US;
        t->slice_left = 0u;
        k->slice_end = now + left;
    }
}

#if DSCHED_NUM_CORES > 1
static void ipi(unsigned c)
{
    dsched_g.stats.ipis++;
    dsched_port_ipi(c);
}
#endif

void dsched_notify_locked(unsigned c)
{
    DSCHED_ASSERT_LOCKED();
    dsched_core_t *k = &dsched_g.core[c];
    if (!k->started) {
        return;
    }
#if DSCHED_NUM_CORES > 1
    dsched_place_offer_locked(c);
    if (c != dsched_this_core()) {
        const dsched_task_t *t = k->cur;
        bool slice = t != NULL && t->state == DSCHED_ST_READY && t->level > 0u && t->policy != DSCHED_FIFO &&
                     k->slice_end == UINT64_MAX && has_peer_locked(c, t);
        /* A demoted task that joined its queue brings the end of its window with it: the core arms it
         * when it takes the interrupt, even when nothing there must switch. */
        bool earlier = dsched_class_next_event_locked(c, dsched_port_now_us()) < k->armed;
        if (dsched_needs_switch_locked(c) || slice || earlier) {
            ipi(c);
        }
        return;
    }
#endif
    if (dsched_needs_switch_locked(c)) {
        dsched_port_switch_request();
    } else {
        dsched_timer_rearm_locked(c);
    }
}

/* --- Block and wake ---------------------------------------------------------------------------- */

void dsched_unwait_locked(dsched_task_t *t)
{
    DSCHED_ASSERT_LOCKED();
    dsched_tq_remove_locked(&t->tq);
    if (t->wait != NULL && !(t->wait_kind & DSCHED_WK_HANDED)) {
        dsched_waitq_t *wq = t->wait;
        uint8_t kind = t->wait_kind;
        dsched_list_remove(&t->link);
        t->wait = NULL;
        t->wait_kind = DSCHED_WK_NONE;
        if (kind == DSCHED_WK_MUTEX) {
            dsched_sync_waiter_left_locked(t, wq);
        }
    }
}

static bool outranks_here(const dsched_task_t *t)
{
#if DSCHED_NUM_CORES > 1
    if (t->home != dsched_this_core()) {
        return false;
    }
#endif
    const dsched_task_t *cur = dsched_g.core[dsched_this_core()].cur;
    return cur != NULL && t->level > cur->level;
}

/* BLOCKED or SUSPENDED to READY, R6 steps 2 to 4: the one way a task that was off the queues comes back, for a
 * wake and for a resume alike. What the class does for a task that was away (window, credit) is done here. */
static void make_ready_locked(dsched_task_t *t, bool *outranks)
{
    dsched_class_wake_locked(t, dsched_port_now_us());
    t->state = DSCHED_ST_READY;
    if (t->on_core != 0u) {
        t->flags = (uint8_t)(t->flags | DSCHED_TF_TAIL);
        if (outranks != NULL) {
            *outranks = false;
        }
        /* The core that runs t was about to switch (t was stopped or blocked), and an "any" task waiting in its
         * queue was kept from an idle core for that reason: it is no longer true. */
        dsched_notify_locked((unsigned)t->on_core - 1u);
        return;
    }
    dsched_rq_insert_locked(t, false);
    if (outranks != NULL) {
        *outranks = outranks_here(t);
    }
    dsched_place_notify_locked(t);
}

bool dsched_wake_locked(dsched_task_t *t, uint8_t reason, bool *outranks)
{
    DSCHED_ASSERT_LOCKED();
    if (outranks != NULL) {
        *outranks = false;
    }
    if (t->state != DSCHED_ST_BLOCKED) {
        return false;
    }
    dsched_unwait_locked(t);
    t->wake = reason;
    make_ready_locked(t, outranks);
    return true;
}

void dsched_block_locked(dsched_task_t *t, dsched_waitq_t *wq, uint8_t kind, uint64_t deadline_us)
{
    DSCHED_ASSERT_LOCKED();
    if (dsched_port_in_irq() || t != dsched_g.core[dsched_this_core()].cur) {
        DSCHED_BUG("dsched: block outside a task that runs");
    }
    if (t->state != DSCHED_ST_READY) {
        /* A stop or a deletion arrived between the caller's irq_off and its lock: the switch below parks it
         * (for good, when it is being deleted), and the caller's loop checks its condition again when it is
         * resumed. */
        t->wake = DSCHED_WAKE_STOP;
        dsched_port_switch_request();
        return;
    }
    t->state = DSCHED_ST_BLOCKED;
    t->wake = DSCHED_WAKE_NONE;
    if (wq != NULL) {
        dsched_waitq_insert_locked(wq, t);
        t->wait = wq;
        t->wait_kind = kind;
    }
    if (deadline_us != DSCHED_FOREVER) {
        dsched_tq_insert_locked(&t->tq, deadline_us);
    }
    dsched_port_switch_request();
}

void dsched_setlevel_locked(dsched_task_t *t)
{
    DSCHED_ASSERT_LOCKED();
    uint8_t lv = t->base > t->inh ? t->base : t->inh;
    if (lv == t->level) {
        return;
    }
    t->level = lv;
    if (t->state == DSCHED_ST_BLOCKED && t->wait != NULL && !(t->wait_kind & DSCHED_WK_HANDED)) {
        dsched_waitq_t *wq = t->wait;
        dsched_list_remove(&t->link);
        dsched_waitq_insert_locked(wq, t);
        if (t->wait_kind == DSCHED_WK_MUTEX) {
            dsched_sync_level_changed_locked(t);
        }
    } else if (t->on_core != 0u) {
        dsched_notify_locked((unsigned)t->on_core - 1u);
    } else if (t->state == DSCHED_ST_READY) {
        /* READY and on no core: queued (I1). A transition that changes the level of a task it has just taken
         * out of the queue sets its state first. */
        DSCHED_INVARIANT(dsched_node_linked(&t->link));
        dsched_rq_remove_locked(t);
        dsched_rq_insert_locked(t, false);
        dsched_place_notify_locked(t);
    }
}

/* --- Tasks ------------------------------------------------------------------------------------ */

static void stack_prepare(uint8_t *base, uint32_t size)
{
    for (uint32_t i = 0; i < size; i++) {
        base[i] = STACK_FILL;
    }
    uint32_t *g = (uint32_t *)(void *)base;
    for (uint32_t i = 0; i < GUARD_WORDS; i++) {
        g[i] = GUARD_MAGIC;
    }
}

static bool stack_damaged(const dsched_task_t *t)
{
    const uint32_t *g = (const uint32_t *)(const void *)t->stack_base;
    for (uint32_t i = 0; i < GUARD_WORDS; i++) {
        if (g[i] != GUARD_MAGIC) {
            return true;
        }
    }
    return false;
}

uint32_t dsched_task_stack_free(const dsched_task_t *t)
{
    const uint32_t *g = (const uint32_t *)(const void *)t->stack_base;
    for (uint32_t i = 0; i < GUARD_WORDS; i++) {
        if (g[i] != GUARD_MAGIC) {
            return UINT32_MAX;
        }
    }
    uint32_t free_b = 0;
    while (GUARD_WORDS * 4u + free_b < t->stack_size && t->stack_base[GUARD_WORDS * 4u + free_b] == STACK_FILL) {
        free_b++;
    }
    return free_b;
}

int dsched_task_init(dsched_task_t *t, const dsched_task_cfg_t *cfg)
{
    if (t == NULL || cfg == NULL || cfg->entry == NULL || cfg->stack == NULL ||
        cfg->stack_size < DSCHED_STACK_MIN || ((uintptr_t)cfg->stack & (DSCHED_STACK_ALIGN - 1u)) != 0u) {
        return -DSCHED_EINVAL;
    }
    zero(t, sizeof *t);
    t->name = cfg->name;
    t->user = cfg->user;
    t->stack_base = cfg->stack;
    t->stack_size = cfg->stack_size;
    dsched_list_init(&t->link);
    dsched_list_init(&t->tq.node);
    t->tq.kind = DSCHED_TQ_TASK;
    int r = dsched_class_task_init(t, cfg);
    if (r != 0) {
        return r;
    }
    stack_prepare(t->stack_base, t->stack_size);
    t->sp = dsched_port_ctx_init(cfg->stack, cfg->stack_size, cfg->entry, cfg->arg);
    dsched_irq_t s = dsched_lock();
    t->state = DSCHED_ST_READY;
    dsched_rq_insert_locked(t, false);
    dsched_place_notify_locked(t);
    dsched_unlock(s);
    return 0;
}

dsched_task_t *dsched_current(void)
{
    dsched_irq_t s = dsched_port_irq_off();
    dsched_task_t *t = dsched_g.core[dsched_this_core()].cur;
    dsched_port_irq_restore(s);
    return t;
}

void dsched_task_exit(void)
{
    dsched_irq_t s = dsched_lock();
    dsched_task_t *t = dsched_g.core[dsched_this_core()].cur;
    if (t == NULL || dsched_port_in_irq()) {
        DSCHED_BUG("dsched: task_exit outside a task");
    }
    if (t->state != DSCHED_ST_ZOMBIE) {
        dsched_unwait_locked(t);
        dsched_sync_task_gone_locked(t);
        t->state = DSCHED_ST_ZOMBIE;
        dsched_list_add_tail(&dsched_g.zombies, &t->link);
    }
    /* A task already ZOMBIE here was claimed by dsched_task_delete(), which finishes it: it is in no list. */
    dsched_port_switch_request();
    dsched_unlock(s);
    DSCHED_BUG("dsched: task_exit returned");
    for (;;) {
    }
}

bool dsched_reap_one(void)
{
    dsched_irq_t s = dsched_lock();
    dsched_task_t *found;
    unsigned slot;
    for (;;) {
        found = NULL;
        for (dsched_node_t *n = dsched_g.zombies.next; n != &dsched_g.zombies; n = n->next) {
            dsched_task_t *z = DSCHED_TASK_OF_LINK(n);
            if (z->on_core == 0u) {
                found = z;
                break;
            }
        }
        if (found == NULL) {
            dsched_unlock(s);
            return false;
        }
        slot = 0;
        while (slot < DSCHED_REAP_SLOTS && dsched_g.reaping[slot] != NULL) {
            slot++;
        }
        if (slot < DSCHED_REAP_SLOTS) {
            break;
        }
        /* Every slot is busy: let the hooks finish, and look again; the zombie may be gone by then. */
        dsched_relock(&s);
    }
    /* FREE is set before the hook runs, because the hook may free the block, and the slot says that the block is
     * still being read: dsched_task_wait_dead() returns only when both are done. */
    dsched_list_remove(&found->link);
    found->state = DSCHED_ST_FREE;
    dsched_g.reaping[slot] = found;
    dsched_unlock(s);
    if (dsched_g.hooks->task_dead != NULL) {
        dsched_g.hooks->task_dead(found);
    }
    s = dsched_lock();
    dsched_g.reaping[slot] = NULL;
    dsched_unlock(s);
    return true;
}

/* The one transition into SUSPENDED for a task other than the caller. Takes `t` out of its queue or wait
 * list, sets the state, and only then gives back what a waker had handed it (the give-back may change its
 * level, which must find it in no queue). A task current on another core keeps its on_core until that core
 * switches. */
static void stop_locked(dsched_task_t *t)
{
    if (t->state == DSCHED_ST_READY && t->on_core == 0u) {
        dsched_rq_remove_locked(t);
    } else if (t->state == DSCHED_ST_BLOCKED) {
        dsched_unwait_locked(t);
    }
    t->state = DSCHED_ST_SUSPENDED;
    dsched_sync_task_stopped_locked(t);
    if (t->on_core != 0u) {
        dsched_notify_locked((unsigned)t->on_core - 1u);
    }
}

/* Returns once the core that ran `t` has switched at least once since the stop: `t` was current there, so it is
 * off the core. Nothing of `t` is read after a relock, because by then it may have ended and been reaped. */
static void wait_off_core_locked(const dsched_task_t *t)
{
    unsigned c = (unsigned)t->on_core - 1u;
    uint16_t epoch = dsched_g.core[c].epoch;
    /* `t` is read only while it is still c's current task, so it cannot have been reaped. A resumed `t`
     * keeps its core: the stop is over. The wait keeps this core's interrupts off: the caller must not be
     * stopped or deleted in the middle of a deletion, which would leave its victim claimed by nobody. */
    while (dsched_g.core[c].cur == t && dsched_g.core[c].epoch == epoch && t->state != DSCHED_ST_READY) {
        dsched_unlock_keep_irq();
#if DSCHED_NUM_CORES > 1
        dsched_port_lock();
#endif
    }
}

bool dsched_gate_locked(dsched_irq_t *s)
{
    for (;;) {
        unsigned c = dsched_this_core();
        dsched_task_t *t = dsched_g.core[c].cur;
        if (t == NULL || t->state == DSCHED_ST_READY || dsched_port_in_irq()) {
            return true;
        }
        t->wake = DSCHED_WAKE_STOP;
        uint16_t epoch = dsched_g.core[c].epoch;
        dsched_port_switch_request();
        dsched_relock(s);
        /* An unmasked caller was switched away inside the relock, which adds one to its core's epoch. A core
         * that did not switch is masked by the caller's own section: the switch cannot come, and the core that
         * stopped this task waits for it with its interrupts off. The epoch is 16 bits and wraps: a task that was
         * resumed meanwhile is READY and goes round again. */
        if (dsched_g.core[c].epoch == epoch && t->state != DSCHED_ST_READY) {
            return false;
        }
    }
}

static void suspend_self(void)
{
    dsched_irq_t s = dsched_lock();
    dsched_task_t *t = dsched_g.core[dsched_this_core()].cur;
    if (t == NULL || dsched_port_in_irq()) {
        DSCHED_BUG("dsched: suspend outside a task");
    }
    if (t->state == DSCHED_ST_READY) {
        t->state = DSCHED_ST_SUSPENDED;
    }
    dsched_port_switch_request();
    dsched_unlock(s);
}

int dsched_task_suspend(dsched_task_t *t)
{
    dsched_irq_t s = dsched_lock();
    if (!dsched_gate_locked(&s)) {
        dsched_unlock(s);
        return -DSCHED_EBUSY;
    }
    dsched_task_t *self = dsched_g.core[dsched_this_core()].cur;
    if (t == NULL || t == self) {
        dsched_unlock(s);
        suspend_self();
        return 0;
    }
    if (t->state == DSCHED_ST_FREE || t->state == DSCHED_ST_ZOMBIE) {
        dsched_unlock(s);
        return -DSCHED_EINVAL;
    }
    if (t->state != DSCHED_ST_SUSPENDED) {
        stop_locked(t);
    }
    if (t->on_core != 0u) {
        wait_off_core_locked(t);
    }
    dsched_unlock(s);
    return 0;
}

void dsched_task_resume(dsched_task_t *t)
{
    dsched_irq_t s = dsched_lock();
    if (t->state == DSCHED_ST_SUSPENDED) {
        t->wake = DSCHED_WAKE_STOP;
        make_ready_locked(t, NULL);
    }
    dsched_unlock(s);
}

/* Delete claims the task: it is stopped and made ZOMBIE in one locked section, and from then on nobody else
 * ends it (a resume ignores it, a second delete or a suspend says -EINVAL, its own task_exit leaves it out of
 * the zombie list, so the reaper never frees it). The deleter alone hands the storage back, once the task is
 * off its core, and until then reads no other core's task but this one, which is its own to read. */
#define DSCHED_REAP_POLL_US 100u

int dsched_task_delete(dsched_task_t *t)
{
    dsched_irq_t s = dsched_lock();
    if (!dsched_gate_locked(&s)) {
        dsched_unlock(s);
        return -DSCHED_EBUSY;
    }
    dsched_task_t *self = dsched_g.core[dsched_this_core()].cur;
    if (t == NULL || t == self) {
        dsched_unlock(s);
        dsched_task_exit();
    }
    if (t->state == DSCHED_ST_FREE || t->state == DSCHED_ST_ZOMBIE) {
        dsched_unlock(s);
        return -DSCHED_EINVAL;
    }
    DSCHED_CHECK_DELETE_BEGUN(t);
    if (t->state != DSCHED_ST_SUSPENDED) {
        stop_locked(t);
    }
    t->state = DSCHED_ST_ZOMBIE;
    if (t->on_core != 0u) {
        wait_off_core_locked(t);
    }
    dsched_sync_task_gone_locked(t);
    t->state = DSCHED_ST_FREE;
    dsched_unlock(s);
    return 0;
}

void dsched_task_wait_dead(const dsched_task_t *t)
{
    for (;;) {
        dsched_irq_t s = dsched_lock();
        /* FREE is set before the hook runs (the hook may free the block), and the block is the caller's again only
         * when the hook has returned. */
        bool dead = t->state != DSCHED_ST_ZOMBIE;
        for (unsigned i = 0; i < DSCHED_REAP_SLOTS; i++) {
            dead = dead && dsched_g.reaping[i] != t;
        }
        dsched_unlock(s);
        if (dead) {
            return;
        }
        dsched_sleep_us(DSCHED_REAP_POLL_US);
    }
}

void dsched_yield(void)
{
    dsched_irq_t s = dsched_lock();
    dsched_core_t *k = &dsched_g.core[dsched_this_core()];
    dsched_task_t *t = k->cur;
    if (t != NULL && t->state == DSCHED_ST_READY && rq_head_level(k) >= t->level && t->level > 0u) {
        t->flags = (uint8_t)(t->flags | DSCHED_TF_TAIL);
        dsched_port_switch_request();
    }
    dsched_unlock(s);
}

void dsched_sleep_until_us(uint64_t deadline_us)
{
    for (;;) {
        dsched_irq_t s = dsched_lock();
        if (dsched_port_now_us() >= deadline_us) {
            dsched_unlock(s);
            return;
        }
        dsched_block_locked(dsched_g.core[dsched_this_core()].cur, NULL, DSCHED_WK_NONE, deadline_us);
        dsched_unlock(s);
    }
}

void dsched_sleep_us(uint64_t us)
{
    uint64_t now = dsched_port_now_us();
    dsched_sleep_until_us(us > UINT64_MAX - now ? UINT64_MAX - 1u : now + us);
}

dsched_stats_t dsched_stats(void)
{
    return dsched_g.stats;
}

/* --- Start, idle, switch ------------------------------------------------------------------------ */

void dsched_init(const dsched_hooks_t *hooks)
{
    zero(&dsched_g, sizeof dsched_g);
    dsched_sync_reset();
    dsched_service_reset();
    dsched_g.hooks = hooks != NULL ? hooks : &no_hooks;
    dsched_list_init(&dsched_g.zombies);
    dsched_list_init(&dsched_g.fired);
    for (unsigned c = 0; c < DSCHED_NUM_CORES; c++) {
        dsched_core_t *k = &dsched_g.core[c];
        dsched_list_init(&k->rq);
        dsched_list_init(&k->tq);
        k->armed = UINT64_MAX;
        k->dem_next = UINT64_MAX;
        k->slice_end = UINT64_MAX;
    }
}

static void idle_entry(void *arg)
{
    (void)arg;
    for (;;) {
        unsigned c = 0;
        dsched_irq_t s = dsched_lock();
        c = dsched_this_core();
        bool work = dsched_needs_switch_locked(c);
        if (work) {
            dsched_port_switch_request();
        }
        dsched_unlock_keep_irq();
        if (!work) {
            dsched_port_idle_wait();
        }
        dsched_port_irq_restore(s);
        if (c == 0u && dsched_g.hooks->idle != NULL) {
            dsched_g.hooks->idle();
        }
    }
}

void dsched_start(void *idle_stack, uint32_t idle_stack_size)
{
    dsched_irq_t s = dsched_lock();
    unsigned c = dsched_this_core();
    dsched_core_t *k = &dsched_g.core[c];
    dsched_task_t *t = &k->idle;
    zero(t, sizeof *t);
    t->name = "idle";
    t->stack_base = idle_stack;
    t->stack_size = idle_stack_size;
    dsched_list_init(&t->link);
    dsched_list_init(&t->tq.node);
    t->tq.kind = DSCHED_TQ_TASK;
    t->policy = DSCHED_FIFO;
    t->flags = DSCHED_TF_IDLE;
    t->home = (uint8_t)c;
    t->allowed = (uint8_t)(1u << c);
    stack_prepare(t->stack_base, t->stack_size);
    t->sp = dsched_port_ctx_init(idle_stack, idle_stack_size, idle_entry, NULL);
    t->state = DSCHED_ST_READY;
    dsched_rq_insert_locked(t, false);
    k->started = 1u;
    k->cur = NULL;
    dsched_unlock(s);
    dsched_port_switch_request();
    DSCHED_BUG("dsched: start returned");
    for (;;) {
    }
}

void dsched_stack_fault(void)
{
    dsched_g.core[dsched_this_core()].fault = 1u;
}

void dsched_on_ipi(void)
{
    dsched_irq_t s = dsched_lock();
    unsigned c = dsched_this_core();
    dsched_slice_update_locked(c, dsched_port_now_us());
    if (dsched_needs_switch_locked(c)) {
        dsched_port_switch_request();
    }
    dsched_timer_rearm_locked(c);
    dsched_unlock(s);
}

void *dsched_switch(void *saved)
{
    dsched_irq_t s = dsched_lock();
    unsigned c = dsched_this_core();
    dsched_core_t *k = &dsched_g.core[c];
    dsched_task_t *t = k->cur;
    uint64_t now = dsched_port_now_us();

    if (t != NULL) {
        bool lost = k->fault != 0u;
        k->fault = 0u;
        if (!lost) {
            t->sp = saved;
        }
        if (lost || (!(t->flags & DSCHED_TF_IDLE) && stack_damaged(t))) {
            /* The hook runs with the lock released but the task still held by this core (on_core set, in no
             * queue): no other core can free it, steal it or run it, and a delete or a stop aimed at it waits
             * for this switch. The hook must not wait for it itself (ADR 050 C14: it only flags). */
            dsched_unlock(s);
            const dsched_hooks_t *h = dsched_g.hooks;
            if (h->stack_overflow == NULL || !h->stack_overflow(t)) {
                DSCHED_BUG("dsched: stack overflow");
            }
            s = dsched_lock();
            now = dsched_port_now_us();
            if (lost) {
                /* No frame of the task was saved, so it cannot run again: it ends here, as if it had called
                 * task_exit. The core's own tasks cannot end. */
                if ((t->flags & DSCHED_TF_IDLE) || t == dsched_g.service) {
                    DSCHED_BUG("dsched: stack fault of an idle or service task");
                }
                if (t->state != DSCHED_ST_ZOMBIE) {
                    dsched_unwait_locked(t);
                    dsched_sync_task_gone_locked(t);
                    t->state = DSCHED_ST_ZOMBIE;
                    dsched_list_add_tail(&dsched_g.zombies, &t->link);
                }
            }
        }
        dsched_class_switch_out_locked(c, t, now);
        t->on_core = 0u;
        k->cur = NULL;
        k->epoch++;
        if (t->state == DSCHED_ST_READY) {
            bool front = !(t->flags & DSCHED_TF_TAIL);
            t->flags = (uint8_t)(t->flags & ~DSCHED_TF_TAIL);
            if (!front || t->policy == DSCHED_FIFO) {
                t->slice_left = 0u;
            } else if (k->slice_end != UINT64_MAX) {
                /* Preempted inside a slice: it keeps what is left, so a faster preemptor cannot give it a new
                 * slice each time. A slice that has ended: behind its equals. (A wake that got here first has
                 * already kept what was left, in slice_update.) */
                t->slice_left = slice_units(k->slice_end, now);
                if (t->slice_left == 0u) {
                    front = false;
                }
            }
            dsched_rq_insert_locked(t, front);
            if (t->home != c) {
                dsched_place_notify_locked(t);
            }
        } else if (t->state == DSCHED_ST_ZOMBIE && dsched_node_linked(&t->link)) {
            dsched_service_kick_locked();
        }
    }

    dsched_task_t *n = rq_head(k);
    bool stolen = false;
#if DSCHED_NUM_CORES > 1
    if (n->flags & DSCHED_TF_IDLE) {
        dsched_task_t *o = dsched_place_steal_locked(c);
        if (o != NULL) {
            n = o;
            stolen = true;
        }
    }
#endif
    if (!stolen) {
        dsched_rq_remove_locked(n);
    }
    k->cur = n;
    k->stolen = stolen ? 1u : 0u;
    n->on_core = (uint8_t)(c + 1u);
    dsched_class_switch_in_locked(c, n, now);
    k->slice_end = UINT64_MAX;
    dsched_timer_rearm_locked(c);
    n->slice_left = 0u;
#if DSCHED_NUM_CORES > 1
    dsched_place_offer_locked(c);
    if (stolen && n->home != c) {
        dsched_place_offer_locked(n->home);
    }
#endif
    if (n != t) {
        dsched_g.stats.switches++;
    }
    void *sp = n->sp;
    dsched_unlock(s);

    return sp;
}
