/*
 * dsched_sync.c — semaphore, mutex with priority inheritance, queue, event group (S2 owns this file).
 *
 * S1 stub: the three hooks the core calls, doing nothing. The public calls of dsched.h are S2's.
 */
#include "dsched_internal.h"

void dsched_sync_waiter_left_locked(dsched_task_t *t, dsched_waitq_t *wq)
{
    (void)t;
    (void)wq;
}

void dsched_sync_level_changed_locked(dsched_task_t *t)
{
    (void)t;
}

void dsched_sync_task_gone_locked(dsched_task_t *t)
{
    (void)t;
}
