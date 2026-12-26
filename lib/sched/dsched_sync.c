/*
 * dsched_sync.c — semaphore, mutex with priority inheritance, queue, event group (ADR 086).
 *
 * A waker hands each waiter what it waited for, under the lock, and marks the task WA_DONE: the
 * semaphore's count, the mutex's ownership, the event group's bits. The queue is the exception: its
 * items stay in the object, a wake is a hint, and the waiter looks again. A waiter that was stopped
 * while it waited left its list (dsched_unwait_locked), so nothing can be handed to it until it is
 * resumed; it then asks again with what is left of its deadline.
 *
 * task.wait_arg is this file's: the event-group condition while a task waits on one, and WA_DONE once
 * the waker handed the task its result. The mark lives in the task, not in task.wake, because
 * dsched_task_resume() overwrites the reason.
 *
 * A task woken with a result keeps `wait` on the list that woke it, with DSCHED_WK_HANDED in wait_kind,
 * until it takes the result. A task stopped or deleted in between gives the result back (revoke_locked()):
 * the token or the mutex goes to the next waiter, or into the object; a queue wake goes to the next waiter
 * of the same list.
 */
#include "dsched_internal.h"

#define DSCHED_EVGRP_WAKES  1u   /* waiters woken in one hold of the lock by dsched_evgrp_set */
#define WA_MASK    DSCHED_EVGRP_BITS
#define WA_ALL     (1u << 24)
#define WA_CLEAR   (1u << 25)
#define WA_DONE    (1u << 26)
#define WA_H_SEM   (1u << 28)   /* handed: the result came from a semaphore, or */
#define WA_H_Q     (1u << 29)   /* from a queue (a hint, not an item); with a mutex neither bit is set */
#define WA_GONE    (1u << 27)   /* the event group was destroyed under the waiter: touch nothing of it */

static dsched_task_t *self_locked(void)
{
    return dsched_g.core[dsched_this_core()].cur;
}

static uint64_t deadline_from(uint64_t timeout_us)
{
    if (timeout_us == DSCHED_FOREVER) {
        return DSCHED_FOREVER;
    }
    uint64_t now = dsched_port_now_us();
    return timeout_us >= DSCHED_FOREVER - now ? DSCHED_FOREVER : now + timeout_us;
}

static bool expired(uint64_t deadline)
{
    return deadline != DSCHED_FOREVER && dsched_port_now_us() >= deadline;
}

/* No <string.h> in lib/sched. */
typedef uint32_t __attribute__((may_alias)) word_t;

/* A word at a time when both ends and the size allow it: the copy runs with the lock held, and a byte loop of a
 * 160-byte item took more than half of the hold limit. */
static void copy_bytes(uint8_t *d, const uint8_t *s, size_t n)
{
    if ((((uintptr_t)d | (uintptr_t)s | n) & 3u) == 0u) {
        word_t *dw = (word_t *)d;
        const word_t *sw = (const word_t *)s;
        for (size_t i = n / 4u; i > 0u; i--) {
            *dw++ = *sw++;
        }
        return;
    }
    while (n--) {
        *d++ = *s++;
    }
}

/* --- Inheritance ----------------------------------------------------------------------------- */

static dsched_mutex_t *mutex_of(dsched_waitq_t *wq)
{
    return DSCHED_CONTAINER(dsched_mutex_t, wq, wq);
}

static void wake_first_locked(dsched_waitq_t *wq, uint32_t arg, bool *outranks);
static void mutex_pass_locked(dsched_mutex_t *m, dsched_task_t *prev);

static uint8_t inherited_locked(const dsched_task_t *o)
{
    uint8_t inh = 0;
    for (const dsched_mutex_t *m = o->held; m != NULL; m = m->next_held) {
        const dsched_task_t *w = dsched_waitq_first(&m->wq);
        if (w != NULL && w->level > inh) {
            inh = w->level;
        }
    }
    return inh;
}

/* Depth of the follow in progress. dsched_setlevel_locked() calls back into this file when the task
 * it moves waits on a mutex, so a chain is walked by that recursion and counted here, under the
 * lock (R1). */
static unsigned s_chain;

void dsched_sync_reset(void)
{
    s_chain = 0;
}

static void owner_update_locked(dsched_mutex_t *m)
{
    dsched_task_t *o = m->owner;
    if (o == NULL) {
        return;
    }
    uint8_t inh = inherited_locked(o);
    if (inh == o->inh) {
        return;
    }
    /* The limit is on raising a level: a chain built one block at a time carries a raised level deeper
     * than the limit, and it must come down the same way, whatever its length. */
    if (inh > o->inh && s_chain >= DSCHED_MUTEX_CHAIN_MAX) {
        dsched_g.stats.chain_limit_hits++;
        return;
    }
    o->inh = inh;
    s_chain++;
    dsched_setlevel_locked(o);
    s_chain--;
}

void dsched_sync_waiter_left_locked(dsched_task_t *t, dsched_waitq_t *wq)
{
    (void)t;
    DSCHED_ASSERT_LOCKED();
    owner_update_locked(mutex_of(wq));
}

void dsched_sync_level_changed_locked(dsched_task_t *t)
{
    DSCHED_ASSERT_LOCKED();
    if (t->wait != NULL) {
        owner_update_locked(mutex_of(t->wait));
    }
}

static void held_remove_locked(dsched_task_t *o, dsched_mutex_t *m)
{
    for (dsched_mutex_t **pp = &o->held; *pp != NULL; pp = &(*pp)->next_held) {
        if (*pp == m) {
            *pp = m->next_held;
            break;
        }
    }
    m->next_held = NULL;
}

/* `t` was handed a result and has not taken it, and is being stopped or deleted: the result goes back.
 * `recompute`: t stays alive, so what it inherits is recomputed when it gives up a mutex. */
static void revoke_locked(dsched_task_t *t, bool recompute)
{
    if ((t->wait_kind & DSCHED_WK_HANDED) == 0u) {
        return;
    }
    dsched_waitq_t *wq = t->wait;
    uint8_t kind = (uint8_t)(t->wait_kind & ~DSCHED_WK_HANDED);
    uint32_t arg = t->wait_arg;
    t->wait = NULL;
    t->wait_kind = DSCHED_WK_NONE;
    t->wait_arg = 0;
    if (kind == DSCHED_WK_MUTEX) {
        dsched_mutex_t *m = mutex_of(wq);
        if (m->owner == t && m->depth == 1u) {
            held_remove_locked(t, m);
            mutex_pass_locked(m, recompute ? t : NULL);
        }
    } else if ((arg & WA_H_SEM) != 0u) {
        dsched_sem_t *sem = DSCHED_CONTAINER(dsched_sem_t, wq, wq);
        if (dsched_waitq_empty(&sem->wq)) {
            /* A token that a give reported as delivered is never lost: with a second give in between, the
             * count may pass `max` until it is taken. */
            sem->count++;
        } else {
            wake_first_locked(&sem->wq, WA_DONE | WA_H_SEM, NULL);
        }
    } else if ((arg & WA_H_Q) != 0u) {
        wake_first_locked(wq, WA_H_Q, NULL);
    }
}

void dsched_sync_task_stopped_locked(dsched_task_t *t)
{
    DSCHED_ASSERT_LOCKED();
    revoke_locked(t, true);
}

void dsched_sync_task_gone_locked(dsched_task_t *t)
{
    DSCHED_ASSERT_LOCKED();
    revoke_locked(t, false);
    for (dsched_mutex_t *m = t->held; m != NULL;) {
        dsched_mutex_t *next = m->next_held;
        m->owner = NULL;
        m->next_held = NULL;
        m = next;
    }
    t->held = NULL;
    /* t is in no queue (current, or stopped), so its level can fall without a re-sort */
    t->inh = 0;
    t->level = t->base;
}

/* --- Waiting --------------------------------------------------------------------------------- */

/* The caller, a task, with the lock held, waits on wq. Comes back with the lock held once it runs
 * again, whoever woke it. */
static void park_locked(dsched_irq_t *s, dsched_task_t *self, dsched_waitq_t *wq, uint8_t kind,
                        uint64_t deadline, uint32_t arg)
{
    self->wait_arg = arg;
    dsched_block_locked(self, wq, kind, deadline);
    if (kind == DSCHED_WK_MUTEX) {
        owner_update_locked(mutex_of(wq));
    }
    dsched_unlock(*s);
    *s = dsched_lock();
    if ((self->wait_kind & DSCHED_WK_HANDED) != 0u) {
        self->wait = NULL;
        self->wait_kind = DSCHED_WK_NONE;
    }
}

static bool take_done_locked(dsched_task_t *self)
{
    bool done = (self->wait_arg & WA_DONE) != 0u;
    self->wait_arg = 0;
    return done;
}

/* A wake that hands `t` a result: the task stays tied to the list it was woken from. */
static void hand_mark_locked(dsched_task_t *t, dsched_waitq_t *wq, uint8_t kind)
{
    t->wait = wq;
    t->wait_kind = (uint8_t)(kind | DSCHED_WK_HANDED);
}

static void wake_first_locked(dsched_waitq_t *wq, uint32_t arg, bool *outranks)
{
    dsched_task_t *w = dsched_waitq_first(wq);
    if (w == NULL) {
        if (outranks != NULL) {
            *outranks = false;
        }
        return;
    }
    w->wait_arg = arg;
    if (dsched_wake_locked(w, DSCHED_WAKE_EVENT, outranks)) {
        hand_mark_locked(w, wq, DSCHED_WK_OBJ);
    }
}

/* --- Semaphore ------------------------------------------------------------------------------- */

void dsched_sem_init(dsched_sem_t *s, uint32_t max, uint32_t initial)
{
    dsched_waitq_init(&s->wq);
    s->max = max;
    s->count = initial > max ? max : initial;
}

int dsched_sem_take(dsched_sem_t *sem, uint64_t timeout_us)
{
    dsched_irq_t s = dsched_lock();
    uint64_t deadline = 0;
    bool timed = false;
    for (;;) {
        if (!dsched_gate_locked(&s)) {
            dsched_unlock(s);
            return -DSCHED_ETIMEDOUT;
        }
        if (sem->count > 0u) {
            sem->count--;
            dsched_unlock(s);
            return 0;
        }
        if (timeout_us == 0u || (timed && expired(deadline))) {
            dsched_unlock(s);
            return -DSCHED_ETIMEDOUT;
        }
        if (!timed) {
            deadline = deadline_from(timeout_us);
            timed = true;
        }
        dsched_task_t *self = self_locked();
        park_locked(&s, self, &sem->wq, DSCHED_WK_OBJ, deadline, 0);
        if (take_done_locked(self)) {
            dsched_unlock(s);
            return 0;
        }
    }
}

int dsched_sem_give(dsched_sem_t *sem, bool *woke_higher)
{
    dsched_irq_t s = dsched_lock();
    int r = 0;
    bool out = false;
    if (!dsched_waitq_empty(&sem->wq)) {
        wake_first_locked(&sem->wq, WA_DONE | WA_H_SEM, &out);
    } else if (sem->count >= sem->max) {
        r = -DSCHED_EOVERFLOW;
    } else {
        sem->count++;
    }
    dsched_unlock(s);
    if (woke_higher != NULL) {
        *woke_higher = out;
    }
    return r;
}

void dsched_sem_deinit(dsched_sem_t *sem)
{
    dsched_irq_t s = dsched_lock();
    if (!dsched_waitq_empty(&sem->wq)) {
        DSCHED_BUG("dsched: semaphore destroyed with waiters");
    }
    dsched_unlock(s);
}

/* --- Mutex ----------------------------------------------------------------------------------- */

void dsched_mutex_init(dsched_mutex_t *m, bool recursive)
{
    dsched_waitq_init(&m->wq);
    m->owner = NULL;
    m->next_held = NULL;
    m->depth = 0;
    m->recursive = recursive ? 1u : 0u;
    m->pad = 0;
}

static void acquire_locked(dsched_mutex_t *m, dsched_task_t *t)
{
    if (t == NULL) {
        DSCHED_BUG("dsched: mutex taken outside a task");
    }
    m->owner = t;
    m->depth = 1;
    m->next_held = t->held;
    t->held = m;
}

int dsched_mutex_lock(dsched_mutex_t *m, uint64_t timeout_us)
{
    dsched_irq_t s = dsched_lock();
    dsched_task_t *self = self_locked();
    uint64_t deadline = 0;
    bool timed = false;
    for (;;) {
        if (!dsched_gate_locked(&s)) {
            dsched_unlock(s);
            return timeout_us == 0u ? -DSCHED_EBUSY : -DSCHED_ETIMEDOUT;
        }
        if (m->depth == 0u) {
            acquire_locked(m, self);
            dsched_unlock(s);
            return 0;
        }
        if (self != NULL && m->owner == self) {
            int r = 0;
            if (m->recursive) {
                m->depth++;
            } else {
                r = -DSCHED_EDEADLK;
            }
            dsched_unlock(s);
            return r;
        }
        if (timeout_us == 0u) {
            dsched_unlock(s);
            return -DSCHED_EBUSY;
        }
        if (timed && expired(deadline)) {
            dsched_unlock(s);
            return -DSCHED_ETIMEDOUT;
        }
        if (!timed) {
            deadline = deadline_from(timeout_us);
            timed = true;
        }
        park_locked(&s, self, &m->wq, DSCHED_WK_MUTEX, deadline, 0);
        if (take_done_locked(self)) {
            dsched_unlock(s);
            return 0;
        }
    }
}

/* The mutex `m`, whose owner `prev` let go of it, goes to its first waiter, or is free. `prev` inherits
 * again from what it still holds. */
static void mutex_pass_locked(dsched_mutex_t *m, dsched_task_t *prev)
{
    dsched_task_t *w = dsched_waitq_first(&m->wq);
    if (w == NULL) {
        m->owner = NULL;
        m->depth = 0;
        return;
    }
    /* Ownership moves before the wake, so the hook the wake runs sees the new owner and recomputes what
     * it inherits from the waiters that remain. */
    acquire_locked(m, w);
    w->wait_arg = WA_DONE;
    if (dsched_wake_locked(w, DSCHED_WAKE_EVENT, NULL)) {
        hand_mark_locked(w, &m->wq, DSCHED_WK_MUTEX);
    }
    if (prev != NULL) {
        uint8_t inh = inherited_locked(prev);
        if (inh != prev->inh) {
            prev->inh = inh;
            dsched_setlevel_locked(prev);
        }
    }
}

int dsched_mutex_unlock(dsched_mutex_t *m)
{
    dsched_irq_t s = dsched_lock();
    dsched_task_t *self = self_locked();
    if (self == NULL || m->owner != self || m->depth == 0u) {
        dsched_unlock(s);
        return -DSCHED_EPERM;
    }
    if (--m->depth > 0u) {
        dsched_unlock(s);
        return 0;
    }
    held_remove_locked(self, m);
    mutex_pass_locked(m, self);
    dsched_unlock(s);
    return 0;
}

void dsched_mutex_deinit(dsched_mutex_t *m)
{
    dsched_irq_t s = dsched_lock();
    if (!dsched_waitq_empty(&m->wq)) {
        DSCHED_BUG("dsched: mutex destroyed with waiters");
    }
    if (m->owner != NULL) {
        held_remove_locked(m->owner, m);
    }
    m->owner = NULL;
    m->depth = 0;
    dsched_unlock(s);
}

/* --- Queue ----------------------------------------------------------------------------------- */

int dsched_queue_init(dsched_queue_t *q, void *buf, uint32_t item_size, uint32_t length)
{
    if (length == 0u || length > UINT16_MAX || item_size > DSCHED_QUEUE_ITEM_MAX || (item_size != 0u && buf == NULL)) {
        return -DSCHED_EINVAL;
    }
    dsched_waitq_init(&q->rq);
    dsched_waitq_init(&q->sq);
    q->buf = buf;
    q->item_size = (uint16_t)item_size;
    q->length = (uint16_t)length;
    q->head = 0;
    q->count = 0;
    return 0;
}

static uint8_t *slot_locked(const dsched_queue_t *q, uint32_t i)
{
    uint32_t idx = (uint32_t)q->head + i;
    if (idx >= q->length) {
        idx -= q->length;
    }
    return q->buf + (size_t)idx * q->item_size;
}

int dsched_queue_send(dsched_queue_t *q, const void *item, bool front, uint64_t timeout_us, bool *woke_higher)
{
    dsched_irq_t s = dsched_lock();
    uint64_t deadline = 0;
    bool timed = false;
    bool out = false;
    int r;
    for (;;) {
        if (q->count < q->length) {
            if (front) {
                q->head = (uint16_t)(q->head == 0u ? q->length - 1u : q->head - 1u);
                copy_bytes(slot_locked(q, 0), item, q->item_size);
            } else {
                copy_bytes(slot_locked(q, q->count), item, q->item_size);
            }
            q->count++;
            wake_first_locked(&q->rq, WA_H_Q, &out);
            if (q->count < q->length) {
                wake_first_locked(&q->sq, WA_H_Q, NULL);
            }
            r = 0;
            break;
        }
        if (timeout_us == 0u || (timed && expired(deadline))) {
            r = -DSCHED_ETIMEDOUT;
            break;
        }
        if (!timed) {
            deadline = deadline_from(timeout_us);
            timed = true;
        }
        dsched_task_t *self = self_locked();
        park_locked(&s, self, &q->sq, DSCHED_WK_OBJ, deadline, 0);
        self->wait_arg = 0;
    }
    dsched_unlock(s);
    if (woke_higher != NULL) {
        *woke_higher = out;
    }
    return r;
}

int dsched_queue_receive(dsched_queue_t *q, void *item, uint64_t timeout_us)
{
    dsched_irq_t s = dsched_lock();
    uint64_t deadline = 0;
    bool timed = false;
    int r;
    for (;;) {
        if (!dsched_gate_locked(&s)) {
            r = -DSCHED_ETIMEDOUT;
            break;
        }
        if (q->count > 0u) {
            copy_bytes(item, slot_locked(q, 0), q->item_size);
            q->head = (uint16_t)(q->head + 1u == q->length ? 0u : q->head + 1u);
            q->count--;
            wake_first_locked(&q->sq, WA_H_Q, NULL);
            if (q->count > 0u) {
                /* A second wake in a hold of its own: the copy and two wakes together passed the hold limit. */
                dsched_unlock(s);
                s = dsched_lock();
                if (q->count > 0u) {
                    wake_first_locked(&q->rq, WA_H_Q, NULL);
                }
            }
            r = 0;
            break;
        }
        if (timeout_us == 0u || (timed && expired(deadline))) {
            r = -DSCHED_ETIMEDOUT;
            break;
        }
        if (!timed) {
            deadline = deadline_from(timeout_us);
            timed = true;
        }
        dsched_task_t *self = self_locked();
        park_locked(&s, self, &q->rq, DSCHED_WK_OBJ, deadline, 0);
        self->wait_arg = 0;
    }
    dsched_unlock(s);
    return r;
}

void dsched_queue_deinit(dsched_queue_t *q)
{
    dsched_irq_t s = dsched_lock();
    if (!dsched_waitq_empty(&q->rq) || !dsched_waitq_empty(&q->sq)) {
        DSCHED_BUG("dsched: queue destroyed with waiters");
    }
    dsched_unlock(s);
}

/* --- Event group ----------------------------------------------------------------------------- */

void dsched_evgrp_init(dsched_evgrp_t *g)
{
    dsched_waitq_init(&g->wq);
    g->bits = 0;
}

static bool cond_met(uint32_t have, uint32_t arg)
{
    uint32_t mask = arg & WA_MASK;
    return (arg & WA_ALL) != 0u ? (have & mask) == mask : (have & mask) != 0u;
}

/* The waiters the new bits satisfy are judged on one value, the group's after the OR, and their
 * clear_on_exit bits go in one step, as FreeRTOS does. Everything that reads the group is done in the first
 * hold: the waiters it satisfies get their result and move to a list on this call's stack, and nothing of the
 * group is read after that, because a woken waiter may destroy it as soon as the lock is released. They are then
 * woken DSCHED_EVGRP_WAKES at a time, the lock released after the scan and between two batches so that no other
 * core waits for more than the scan or that many wakes. This core's interrupts stay off throughout, so the caller cannot be stopped or deleted
 * with waiters left on its stack; the waiters themselves can be, by another core, and then leave the list as
 * from any wait list (dsched_unwait_locked). */
int dsched_evgrp_set(dsched_evgrp_t *g, uint32_t bits, bool *woke_higher)
{
    if ((bits & ~DSCHED_EVGRP_BITS) != 0u) {
        return -DSCHED_EINVAL;
    }
    bool any_higher = false;
    uint32_t clear = 0;
    dsched_waitq_t batch;
    dsched_waitq_init(&batch);
    dsched_irq_t s = dsched_lock();
    g->bits |= bits;
    uint32_t snapshot = g->bits;
    for (dsched_node_t *n = g->wq.head.next; n != &g->wq.head;) {
        dsched_node_t *next = n->next;
        dsched_task_t *w = DSCHED_TASK_OF_LINK(n);
        if (cond_met(snapshot, w->wait_arg)) {
            if ((w->wait_arg & WA_CLEAR) != 0u) {
                clear |= w->wait_arg & WA_MASK;
            }
            w->wait_arg = (snapshot & WA_MASK) | WA_DONE;
            dsched_list_remove(&w->link);
            dsched_list_add_tail(&batch.head, &w->link);
            w->wait = &batch;
        }
        n = next;
    }
    g->bits &= ~clear;
    while (!dsched_waitq_empty(&batch)) {
        dsched_unlock_keep_irq();
#if DSCHED_NUM_CORES > 1
        dsched_port_lock();
#endif
        for (unsigned i = 0; i < DSCHED_EVGRP_WAKES; i++) {
            dsched_task_t *w = dsched_waitq_first(&batch);
            if (w == NULL) {
                break;
            }
            bool out = false;
            dsched_wake_locked(w, DSCHED_WAKE_EVENT, &out);
            any_higher = any_higher || out;
        }
    }
    dsched_unlock(s);
    if (woke_higher != NULL) {
        *woke_higher = any_higher;
    }
    return 0;
}

int dsched_evgrp_clear(dsched_evgrp_t *g, uint32_t bits)
{
    if ((bits & ~DSCHED_EVGRP_BITS) != 0u) {
        return -DSCHED_EINVAL;
    }
    dsched_irq_t s = dsched_lock();
    g->bits &= ~bits;
    dsched_unlock(s);
    return 0;
}

uint32_t dsched_evgrp_get(dsched_evgrp_t *g)
{
    dsched_irq_t s = dsched_lock();
    uint32_t v = g->bits;
    dsched_unlock(s);
    return v;
}

int dsched_evgrp_wait(dsched_evgrp_t *g, uint32_t bits, bool clear_on_exit, bool wait_all,
                      uint64_t timeout_us, uint32_t *out_bits)
{
    if (bits == 0u || (bits & ~DSCHED_EVGRP_BITS) != 0u) {
        return -DSCHED_EINVAL;
    }
    uint32_t arg = bits | (wait_all ? WA_ALL : 0u) | (clear_on_exit ? WA_CLEAR : 0u);
    dsched_irq_t s = dsched_lock();
    uint64_t deadline = 0;
    bool timed = false;
    uint32_t seen;
    int r;
    for (;;) {
        if (!dsched_gate_locked(&s)) {
            seen = g->bits;
            r = -DSCHED_ETIMEDOUT;
            break;
        }
        if (cond_met(g->bits, arg)) {
            seen = g->bits;
            if (clear_on_exit) {
                g->bits &= ~bits;
            }
            r = 0;
            break;
        }
        if (timeout_us == 0u || (timed && expired(deadline))) {
            seen = g->bits;
            r = -DSCHED_ETIMEDOUT;
            break;
        }
        if (!timed) {
            deadline = deadline_from(timeout_us);
            timed = true;
        }
        dsched_task_t *self = self_locked();
        park_locked(&s, self, &g->wq, DSCHED_WK_OBJ, deadline, arg);
        if ((self->wait_arg & WA_DONE) != 0u) {
            seen = self->wait_arg & WA_MASK;
            self->wait_arg = 0;
            r = 0;
            break;
        }
        if ((self->wait_arg & WA_GONE) != 0u) {
            self->wait_arg = 0;
            seen = 0;
            r = -DSCHED_ETIMEDOUT;
            break;
        }
        self->wait_arg = 0;
    }
    dsched_unlock(s);
    if (out_bits != NULL) {
        *out_bits = seen;
    }
    return r;
}

/* As FreeRTOS does, a group destroyed with waiters releases them, and they return a timeout with no
 * bits. As in dsched_evgrp_set, the first hold moves them to a list on this call's stack, because the first
 * one woken may destroy the group's storage, and they are woken DSCHED_EVGRP_WAKES at a time. */
void dsched_evgrp_deinit(dsched_evgrp_t *g)
{
    dsched_waitq_t batch;
    dsched_waitq_init(&batch);
    dsched_irq_t s = dsched_lock();
    while (!dsched_waitq_empty(&g->wq)) {
        dsched_task_t *w = dsched_waitq_first(&g->wq);
        w->wait_arg = WA_GONE;
        dsched_list_remove(&w->link);
        dsched_list_add_tail(&batch.head, &w->link);
        w->wait = &batch;
    }
    while (!dsched_waitq_empty(&batch)) {
        dsched_unlock_keep_irq();
#if DSCHED_NUM_CORES > 1
        dsched_port_lock();
#endif
        for (unsigned i = 0; i < DSCHED_EVGRP_WAKES; i++) {
            dsched_task_t *w = dsched_waitq_first(&batch);
            if (w == NULL) {
                break;
            }
            dsched_wake_locked(w, DSCHED_WAKE_EVENT, NULL);
        }
    }
    dsched_unlock(s);
}
