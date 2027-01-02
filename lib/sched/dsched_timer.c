/* dsched_timer.c — per-core timer queue, timeouts, next event (R5, R7). */
#include "dsched_internal.h"

uint64_t dsched_now_us(void)
{
    return dsched_port_now_us();
}

void dsched_tq_link_locked(dsched_tq_t *e, uint64_t deadline_us)
{
    DSCHED_ASSERT_LOCKED();
    unsigned c = dsched_this_core();
    dsched_node_t *h = &dsched_g.core[c].tq;
    dsched_node_t *n = h->prev;
    while (n != h && ((dsched_tq_t *)n)->deadline > deadline_us) {
        n = n->prev;
    }
    e->deadline = deadline_us;
    e->core = (uint8_t)c;
    e->state = DSCHED_TQ_ARMED;
    dsched_list_add_after(n, &e->node);
}

void dsched_tq_insert_locked(dsched_tq_t *e, uint64_t deadline_us)
{
    dsched_tq_link_locked(e, deadline_us);
    unsigned c = dsched_this_core();
    if (dsched_g.core[c].tq.next == &e->node) {
        dsched_timer_rearm_locked(c);
    }
}

void dsched_tq_remove_locked(dsched_tq_t *e)
{
    DSCHED_ASSERT_LOCKED();
    if (e->state != DSCHED_TQ_ARMED) {
        return;
    }
    dsched_list_remove(&e->node);
    e->state = DSCHED_TQ_IDLE;
}

void dsched_timer_rearm_locked(unsigned c)
{
    dsched_timer_rearm_at_locked(c, dsched_port_now_us());
}

void dsched_timer_rearm_at_locked(unsigned c, uint64_t now)
{
    DSCHED_ASSERT_LOCKED();
    dsched_core_t *k = &dsched_g.core[c];
    dsched_slice_update_locked(c, now);
    uint64_t next = k->slice_end;
    if (k->tq.next != &k->tq) {
        uint64_t d = ((dsched_tq_t *)k->tq.next)->deadline;
        next = d < next ? d : next;
    }
    uint64_t cls = dsched_class_next_event_locked(c, now);
    next = cls < next ? cls : next;
    if (next != k->armed) {
        k->armed = next;
        dsched_port_timer_arm(next);
    }
}

void dsched_on_timer(void)
{
    dsched_irq_t s = dsched_lock();
    unsigned c = dsched_this_core();
    dsched_core_t *k = &dsched_g.core[c];
    dsched_g.stats.timer_irqs++;
    k->armed = UINT64_MAX;
    for (;;) {
        uint64_t now = dsched_port_now_us();
        dsched_node_t *h = k->tq.next;
        if (h == &k->tq || ((dsched_tq_t *)h)->deadline > now) {
            break;
        }
        dsched_tq_t *e = (dsched_tq_t *)h;
        dsched_tq_remove_locked(e);
        if (e->kind == DSCHED_TQ_TASK) {
            dsched_wake_locked(DSCHED_CONTAINER(dsched_task_t, tq, e), DSCHED_WAKE_TIMEOUT, NULL);
        } else {
            dsched_service_fire_locked(DSCHED_CONTAINER(dsched_timer_t, tq, e), now);
        }
        dsched_relock(&s);
    }

    uint64_t now = dsched_port_now_us();
    dsched_task_t *overrun = dsched_class_tick_locked(c, now);
    dsched_slice_update_locked(c, now);
    dsched_task_t *cur = k->cur;
    if (k->slice_end != UINT64_MAX && now >= k->slice_end && cur != NULL && cur->state == DSCHED_ST_READY) {
        cur->flags = (uint8_t)(cur->flags | DSCHED_TF_TAIL);
        k->slice_end = UINT64_MAX;
        dsched_port_switch_request();
    }
    dsched_timer_rearm_at_locked(c, now);
    dsched_unlock(s);
    if (overrun != NULL && dsched_g.hooks->budget_overrun != NULL) {
        dsched_g.hooks->budget_overrun(overrun);
    }
}
