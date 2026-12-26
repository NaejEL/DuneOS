#include "duneos/pm_suspend.h"

#include <errno.h>

int pm_suspend_decide(bool have_wake_pin, uint32_t cpu_holders, uint32_t flags,
                      uint32_t timer_s)
{
    if (flags & ~PM_SUSPEND_FORCE)
        return -EINVAL;
    if (timer_s > PM_SUSPEND_TIMER_MAX_S)
        return -EINVAL;
    if (!have_wake_pin)
        return -ENOTSUP;
    if (cpu_holders > 0 && !(flags & PM_SUSPEND_FORCE))
        return -EBUSY;
    return 0;
}

bool pm_recovery_check_skipped(duneos_reset_cause_t cause)
{
    return cause == DUNEOS_RESET_DEEP_SLEEP;
}

uint32_t pm_boot_wake(duneos_reset_cause_t cause, duneos_sleep_wake_t wake)
{
    if (cause != DUNEOS_RESET_DEEP_SLEEP)
        return PM_WAKE_NONE;
    switch (wake) {
    case DUNEOS_SLEEP_WAKE_PIN:   return PM_WAKE_PIN;
    case DUNEOS_SLEEP_WAKE_TIMER: return PM_WAKE_TIMER;
    default:                      return PM_WAKE_OTHER;
    }
}
