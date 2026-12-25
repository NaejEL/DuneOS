/*
 * dsched_service.c — software timers and the timer-service task (ADR 086).
 *
 * A timer expires in the interrupt of the core that armed it (dsched_on_timer), which moves it to
 * dsched_g.fired and wakes the service; the service runs the callbacks and hands finished tasks back,
 * both outside the lock. A timer has one list node, so a periodic timer is armed again by the service
 * when it takes the timer off the fired list, from the deadline it missed, and not by the interrupt.
 */
#include "dsched_internal.h"

static dsched_waitq_t s_service_wq;

/* The timer whose callback the service took off the fired list and has not finished, or NULL. It is
 * compared, never dereferenced: a callback may free its timer, and the service writes nothing to a timer
 * once the callback has started. Under the lock (R1). */
static const dsched_timer_t *s_running;

void dsched_service_reset(void)
{
    s_running = NULL;
}

/* --- Timers ---------------------------------------------------------------------------------- */

void dsched_timer_init(dsched_timer_t *tm, dsched_timer_cb_t cb, void *arg)
{
    dsched_list_init(&tm->tq.node);
    tm->tq.deadline = 0;
    tm->tq.kind = DSCHED_TQ_TIMER;
    tm->tq.state = DSCHED_TQ_IDLE;
    tm->tq.core = 0;
    tm->tq.spare = 0;
    tm->cb = cb;
    tm->arg = arg;
    tm->period_us = 0;
}

static void disarm_locked(dsched_timer_t *tm)
{
    if (tm->tq.state == DSCHED_TQ_ARMED) {
        dsched_tq_remove_locked(&tm->tq);
    } else if (tm->tq.state == DSCHED_TQ_FIRED) {
        dsched_list_remove(&tm->tq.node);
        tm->tq.state = DSCHED_TQ_IDLE;
    }
}

int dsched_timer_start(dsched_timer_t *tm, uint64_t delay_us, uint32_t period_us)
{
    if (tm == NULL || tm->cb == NULL) {
        return -DSCHED_EINVAL;
    }
    dsched_irq_t s = dsched_lock();
    disarm_locked(tm);
    uint64_t now = dsched_port_now_us();
    tm->period_us = period_us;
    dsched_tq_insert_locked(&tm->tq, delay_us >= UINT64_MAX - now ? UINT64_MAX - 1u : now + delay_us);
    dsched_unlock(s);
    return 0;
}

int dsched_timer_stop(dsched_timer_t *tm)
{
    if (tm == NULL) {
        return -DSCHED_EINVAL;
    }
    dsched_irq_t s = dsched_lock();
    disarm_locked(tm);
    /* A callback the service took before this stop cannot be recalled: it is committed, and starts or runs
     * on the service's core. Its own timer, stopped by the callback itself, has nothing to wait for. */
    int r = 0;
    if (s_running == tm && (dsched_port_in_irq() || dsched_g.core[dsched_this_core()].cur != dsched_g.service)) {
        r = -DSCHED_EBUSY;
    }
    dsched_unlock(s);
    return r;
}

bool dsched_timer_active(const dsched_timer_t *tm)
{
    dsched_irq_t s = dsched_lock();
    bool active = tm->tq.state != DSCHED_TQ_IDLE;
    dsched_unlock(s);
    return active;
}

/* --- Hooks of the core ----------------------------------------------------------------------- */

void dsched_service_kick_locked(void)
{
    DSCHED_ASSERT_LOCKED();
    dsched_task_t *sv = dsched_g.service;
    if (sv != NULL && sv->state == DSCHED_ST_BLOCKED && sv->wait == &s_service_wq) {
        dsched_wake_locked(sv, DSCHED_WAKE_EVENT, NULL);
    }
}

void dsched_service_fire_locked(dsched_timer_t *tm, uint64_t now)
{
    (void)now;
    DSCHED_ASSERT_LOCKED();
    tm->tq.state = DSCHED_TQ_FIRED;
    dsched_list_add_tail(&dsched_g.fired, &tm->tq.node);
    dsched_service_kick_locked();
}

/* --- The service task ------------------------------------------------------------------------ */

static bool zombie_ready_locked(void)
{
    for (dsched_node_t *n = dsched_g.zombies.next; n != &dsched_g.zombies; n = n->next) {
        if (DSCHED_TASK_OF_LINK(n)->on_core == 0u) {
            return true;
        }
    }
    return false;
}

/* One expired timer, taken off the fired list; a periodic one is armed again before the callback runs,
 * so a stop made by the callback finds it armed. */
static dsched_timer_t *take_fired_locked(void)
{
    if (dsched_list_empty(&dsched_g.fired)) {
        return NULL;
    }
    dsched_node_t *n = dsched_g.fired.next;
    dsched_timer_t *tm = DSCHED_CONTAINER(dsched_timer_t, tq.node, n);
    dsched_list_remove(n);
    tm->tq.state = DSCHED_TQ_IDLE;
    s_running = tm;
    if (tm->period_us != 0u) {
        uint64_t now = dsched_port_now_us();
        uint64_t next = tm->tq.deadline + tm->period_us;
        if (next <= now) {
            uint64_t late = now - tm->tq.deadline;
            next = late <= UINT32_MAX
                       ? tm->tq.deadline + ((uint64_t)((uint32_t)late / tm->period_us) + 1u) * tm->period_us
                       : now + tm->period_us;
        }
        dsched_tq_insert_locked(&tm->tq, next);
    }
    return tm;
}

static void service_entry(void *arg)
{
    (void)arg;
    for (;;) {
        dsched_irq_t s = dsched_lock();
        dsched_timer_t *tm = take_fired_locked();
        if (tm != NULL) {
            dsched_timer_cb_t cb = tm->cb;
            void *cb_arg = tm->arg;
            dsched_unlock(s);
            cb(cb_arg);
            s = dsched_lock();
            s_running = NULL;
            dsched_unlock(s);
            continue;
        }
        if (zombie_ready_locked()) {
            dsched_unlock(s);
            dsched_reap_one();
            continue;
        }
        dsched_task_t *self = dsched_g.core[dsched_this_core()].cur;
        dsched_block_locked(self, &s_service_wq, DSCHED_WK_OBJ, DSCHED_FOREVER);
        dsched_unlock(s);
    }
}

int dsched_service_start(dsched_task_t *t, void *stack, uint32_t stack_size, const char *name)
{
    if (t == NULL || stack == NULL) {
        return -DSCHED_EINVAL;
    }
    dsched_irq_t s = dsched_lock();
    bool taken = dsched_g.service != NULL;
    dsched_unlock(s);
    if (taken) {
        return -DSCHED_EINVAL;
    }
    dsched_waitq_init(&s_service_wq);
    dsched_task_cfg_t cfg = {
        .name = name,
        .entry = service_entry,
        .arg = NULL,
        .stack = stack,
        .stack_size = stack_size,
        .level = DSCHED_LEVEL_TIMER_SERVICE,
        .policy = DSCHED_FIFO,
        .role = DSCHED_ROLE_APP,
        .core = DSCHED_CORE_ANY,
    };
    s = dsched_lock();
    dsched_g.service = t;
    dsched_unlock(s);
    int r = dsched_task_init(t, &cfg);
    if (r != 0) {
        s = dsched_lock();
        dsched_g.service = NULL;
        dsched_unlock(s);
    }
    return r;
}
