/*
 * dsched_service.c — software timers, the timer-service task, the reaper loop (S2 owns this file).
 *
 * S1 stub: the two hooks the core calls, doing nothing. The public calls of dsched.h are S2's.
 */
#include "dsched_internal.h"

void dsched_service_kick_locked(void)
{
}

void dsched_service_fire_locked(dsched_timer_t *tm, uint64_t now)
{
    (void)tm;
    (void)now;
}
