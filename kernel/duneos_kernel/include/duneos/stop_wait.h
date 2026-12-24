#pragma once

#include <errno.h>
#include <stdbool.h>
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

/*
 * The same wait for a call that runs inside a kernel section. It also ends once the
 * grace period of a stop that was requested is over, even when a handler ran or SIG_IGN
 * discarded the signal: the supervisor cannot delete a task inside a section, so it
 * waits for the section to end, and a healthy wait of 20 or 30 s must not outlast the
 * liveness bound. The call that ends here returns, the section closes, and the app is
 * deleted with nothing half done: by the timer at its next tick, or by the end of the
 * outermost section itself (duneos_supervisor_io_leave), whichever sees depth 0 first. Never used outside a section: a handled
 * signal there ends the call with EINTR at its own safe point.
 */
static inline int duneos_sem_take_stop_in_section(osal_sem_t sem, uint32_t timeout_ms)
{
    uint32_t left = timeout_ms;
    for (;;) {
        uint32_t slice = (left == OSAL_WAIT_FOREVER || left > DUNEOS_STOP_SLICE_MS)
                             ? DUNEOS_STOP_SLICE_MS
                             : left;
        if (osal_sem_take(sem, slice) == 0) return 0;
        if (duneos_supervisor_stop_pending() || duneos_supervisor_stop_overdue()) return -EINTR;
        if (left == OSAL_WAIT_FOREVER) continue;
        left -= slice;
        if (left == 0) return -ETIMEDOUT;
    }
}

/*
 * The `go_on` of a transmit wait (duneos_hal_tx_wait_t): a slice of the frame went by with
 * the transmitter still busy. It marks progress for the section the write runs in and
 * answers false once a stop is pending or overdue, which cancels the frame.
 */
static inline bool duneos_tx_go_on(void *ctx)
{
    (void)ctx;
    duneos_supervisor_io_progress();
    return !duneos_supervisor_stop_pending() && !duneos_supervisor_stop_overdue();
}
