/* The two clocks, over the HAL's: CLOCK_MONOTONIC is it, CLOCK_REALTIME is it plus what settimeofday() set. */
#include <errno.h>
#include <stdint.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>

#include "duneos/hal_time.h"
#include "duneos/osal.h"
#include "posix_task.h"

#define US 1000000

static osal_spinlock_t s_mux = OSAL_SPINLOCK_INIT;
static int64_t         s_real_offset_us;

static int64_t real_us(void)
{
    osal_critical_enter(&s_mux);
    int64_t offset = s_real_offset_us;
    osal_critical_exit(&s_mux);
    return (int64_t)duneos_hal_monotonic_us() + offset;
}

int clock_gettime(clockid_t clock, struct timespec *ts)
{
    if (!ts || (clock != CLOCK_REALTIME && clock != CLOCK_MONOTONIC)) {
        errno = EINVAL;
        return -1;
    }
    int64_t us = clock == CLOCK_REALTIME ? real_us() : (int64_t)duneos_hal_monotonic_us();
    ts->tv_sec = (time_t)(us / US);
    ts->tv_nsec = (long)(us % US) * 1000;
    return 0;
}

int gettimeofday(struct timeval *restrict tv, void *restrict tz)
{
    (void)tz;
    int64_t us = real_us();
    if (tv) {
        tv->tv_sec = (time_t)(us / US);
        tv->tv_usec = (suseconds_t)(us % US);
    }
    return 0;
}

int settimeofday(const struct timeval *tv, const struct timezone *tz)
{
    (void)tz;
    if (!tv) {
        errno = EINVAL;
        return -1;
    }
    osal_critical_enter(&s_mux);
    s_real_offset_us = (int64_t)tv->tv_sec * US + tv->tv_usec - (int64_t)duneos_hal_monotonic_us();
    osal_critical_exit(&s_mux);
    return 0;
}

uint32_t posix_ms_until(const struct timespec *abstime)
{
    int64_t left = (int64_t)abstime->tv_sec * US + abstime->tv_nsec / 1000 - real_us();
    if (left <= 0) return 0;
    int64_t ms = (left + 999) / 1000;
    return ms >= OSAL_WAIT_FOREVER ? OSAL_WAIT_FOREVER - 1u : (uint32_t)ms;
}

int usleep(useconds_t us)
{
    osal_sleep_us(us);
    return 0;
}
