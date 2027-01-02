/* The one clock that kernel/duneos_posix asks for besides the scheduler's: the date, which is ESP-IDF's here. */
#include "posix_task.h"

#include <sys/time.h>

#include "duneos/osal.h"

uint32_t posix_ms_until(const struct timespec *abstime)
{
    struct timeval now;
    gettimeofday(&now, NULL);
    int64_t left = ((int64_t)abstime->tv_sec - now.tv_sec) * 1000000 + abstime->tv_nsec / 1000 - now.tv_usec;
    if (left <= 0) return 0;
    int64_t ms = (left + 999) / 1000;
    return ms >= OSAL_WAIT_FOREVER ? OSAL_WAIT_FOREVER - 1u : (uint32_t)ms;
}
