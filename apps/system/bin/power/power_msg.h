#pragma once

#include <errno.h>
#include <stdint.h>
#include <stdio.h>

#include <duneos/pm_ioctl.h>

/* The line `power sleep` prints for a refused PM_SUSPEND. cpu_locks is the count
 * PM_GET_STATUS reports after the refusal. With PM_SUSPEND_FORCE the kernel does
 * not look at CPU locks, so an EBUSY then is the wake pin, and "-f overrides" is
 * only offered to a caller that did not pass it. EAGAIN is the SD card that
 * cannot be unmounted. */
static inline void power_sleep_msg(int err, uint32_t flags, uint32_t cpu_locks,
                                   const char *err_text, char *out, size_t cap)
{
    const int forced = (flags & PM_SUSPEND_FORCE) != 0;
    if (err == EBUSY && !forced && cpu_locks > 0)
        snprintf(out, cap, "busy: %u CPU lock(s) held (power status names them); "
                 "power sleep -f overrides", (unsigned)cpu_locks);
    else if (err == EBUSY)
        snprintf(out, cap, "busy: the wake pin stays pressed");
    else if (err == EAGAIN)
        snprintf(out, cap, "busy: the SD card cannot be unmounted (a file is open or "
                 "a transfer runs)%s", forced ? "" : "; power sleep -f overrides");
    else if (err == ENOTSUP)
        snprintf(out, cap, "this board has no wake pin and cannot deep-sleep");
    else
        snprintf(out, cap, "sleep refused: %s", err_text);
}
