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
 * Known limit, shared with FreeRTOS: a queue waiter that was woken and is deleted before it runs
 * leaves its item in the queue with the next waiter asleep, until the next send or receive.
 */
#include "dsched_internal.h"

#define WA_MASK    DSCHED_EVGRP_BITS
#define WA_ALL     (1u << 24)
#define WA_CLEAR   (1u << 25)
#define WA_DONE    (1u << 26)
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
static void copy_bytes(uint8_t *d, const uint8_t *s, size_t n)
{
    while (n--) {
        *d++ = *s++;
    }
}

/* --- Inheritance ----------------------------------------------------------------------------- */

static dsched_mutex_t *mutex_of(dsched_waitq_t *wq)
{
    return DSCHED_CONTAINER(dsched_mutex_t, wq, wq);
}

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

void dsched_sync_task_stopped_locked(dsched_task_t *t)
{
    (void)t;
}

void dsched_sync_task_gone_locked(dsched_task_t *t)
{
    DSCHED_ASSERT_LOCKED();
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
}

static bool take_done_locked(dsched_task_t *self)
{
    bool done = (self->wait_arg & WA_DONE) != 0u;
    self->wait_arg = 0;
    return done;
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
    dsched_wake_locked(w, DSCHED_WAKE_EVENT, outranks);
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
        wake_first_locked(&sem->wq, WA_DONE, &out);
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
    dsched_task_t *w = dsched_waitq_first(&m->wq);
    if (w == NULL) {
        m->owner = NULL;
    } else {
        /* Ownership moves before the wake, so the hook the wake runs sees the new owner and
         * recomputes what it inherits from the waiters that remain. */
        acquire_locked(m, w);
        w->wait_arg = WA_DONE;
        dsched_wake_locked(w, DSCHED_WAKE_EVENT, NULL);
        uint8_t inh = inherited_locked(self);
        if (inh != self->inh) {
            self->inh = inh;
            dsched_setlevel_locked(self);
        }
    }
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
    if (length == 0u || length > UINT16_MAX || item_size > UINT16_MAX || (item_size != 0u && buf == NULL)) {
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
            wake_first_locked(&q->rq, 0, &out);
            if (q->count < q->length) {
                wake_first_locked(&q->sq, 0, NULL);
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
        park_locked(&s, self_locked(), &q->sq, DSCHED_WK_OBJ, deadline, 0);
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
        if (q->count > 0u) {
            copy_bytes(item, slot_locked(q, 0), q->item_size);
            q->head = (uint16_t)(q->head + 1u == q->length ? 0u : q->head + 1u);
            q->count--;
            wake_first_locked(&q->sq, 0, NULL);
            if (q->count > 0u) {
                wake_first_locked(&q->rq, 0, NULL);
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
        park_locked(&s, self_locked(), &q->rq, DSCHED_WK_OBJ, deadline, 0);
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

/* The waiters the new bits satisfy are judged on one value, the group's after the OR; their clear_on_exit
 * bits go in one step, and they leave the group's list for a list of this call before any is woken, so
 * that the relock between two wakes finds the group untouched: a woken waiter may destroy it. Nothing
 * of the group is read or written after the last move. */
int dsched_evgrp_set(dsched_evgrp_t *g, uint32_t bits, bool *woke_higher)
{
    if ((bits & ~DSCHED_EVGRP_BITS) != 0u) {
        return -DSCHED_EINVAL;
    }
    bool any_higher = false;
    dsched_waitq_t batch;
    dsched_waitq_init(&batch);
    uint32_t clear = 0;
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
            dsched_list_remove(n);
            dsched_list_add_tail(&batch.head, n);
            w->wait = &batch;
        }
        n = next;
    }
    g->bits &= ~clear;
    for (;;) {
        dsched_task_t *w = dsched_waitq_first(&batch);
        if (w == NULL) {
            break;
        }
        bool out = false;
        dsched_wake_locked(w, DSCHED_WAKE_EVENT, &out);
        any_higher = any_higher || out;
        dsched_relock(&s);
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

/* As FreeRTOS does, a group destroyed with waiters releases them, and they return a timeout with no bits.
 * They are moved to a list of this call first: once woken they may run on another core and the group's
 * storage is theirs to reuse. */
void dsched_evgrp_deinit(dsched_evgrp_t *g)
{
    dsched_waitq_t batch;
    dsched_waitq_init(&batch);
    dsched_irq_t s = dsched_lock();
    for (dsched_node_t *n = g->wq.head.next; n != &g->wq.head;) {
        dsched_node_t *next = n->next;
        dsched_task_t *w = DSCHED_TASK_OF_LINK(n);
        w->wait_arg = WA_GONE;
        dsched_list_remove(n);
        dsched_list_add_tail(&batch.head, n);
        w->wait = &batch;
        n = next;
    }
    for (;;) {
        dsched_task_t *w = dsched_waitq_first(&batch);
        if (w == NULL) {
            break;
        }
        dsched_wake_locked(w, DSCHED_WAKE_EVENT, NULL);
        dsched_relock(&s);
    }
    dsched_unlock(s);
}
