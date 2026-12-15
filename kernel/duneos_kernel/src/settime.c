#include "duneos/settime.h"

#include <errno.h>

int duneos_settime_apply(const struct timeval *tv, const void *tz,
                         duneos_settime_ptr_ok_fn ptr_ok,
                         duneos_settime_set_fn set)
{
    (void)tz;
    if (!tv) { errno = EINVAL; return -1; }
    if (!ptr_ok(tv, sizeof(*tv))) { errno = EFAULT; return -1; }
    if (tv->tv_sec < 0 || tv->tv_usec < 0 || tv->tv_usec >= 1000000) {
        errno = EINVAL;
        return -1;
    }
    return set(tv);
}
