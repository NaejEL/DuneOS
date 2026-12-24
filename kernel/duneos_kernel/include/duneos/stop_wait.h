#pragma once

#include <errno.h>
#include <stdint.h>

#include "duneos/osal.h"
#include "duneos/supervisor.h"
#include "duneos/supervisor_policy.h"

/*
 * A semaphore wait that sees a stop request: one DUNEOS_STOP_SLICE_MS at a time,
 * with a look at the calling task's stop between two slices, so a wait of many
 * seconds ends within a slice of the stop (ADR 060 addendum). 0 when the
 * semaphore was taken, -ETIMEDOUT when `timeout_ms` elapsed (OSAL_WAIT_FOREVER
 * never does), -EINTR when a stop is pending: the caller gives up what it was
 * waiting for, and a wait outside a kernel section then calls
 * duneos_supervisor_signal_point(), which ends the app.
 */
static inline int duneos_sem_take_stop(osal_sem_t sem, uint32_t timeout_ms)
{
    uint32_t left = timeout_ms;
    for (;;) {
        uint32_t slice = (left == OSAL_WAIT_FOREVER || left > DUNEOS_STOP_SLICE_MS)
                             ? DUNEOS_STOP_SLICE_MS
                             : left;
        if (osal_sem_take(sem, slice) == 0) return 0;
        if (duneos_supervisor_stop_pending()) return -EINTR;
        if (left == OSAL_WAIT_FOREVER) continue;
        left -= slice;
        if (left == 0) return -ETIMEDOUT;
    }
}
