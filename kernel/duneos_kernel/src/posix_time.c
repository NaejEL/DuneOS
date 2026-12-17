#include "duneos/posix_time.h"

#include <errno.h>

#define USEC_PER_SEC  1000000LL
#define NSEC_PER_USEC 1000L
#define NSEC_PER_SEC  1000000000L

static int timespec_valid(const struct timespec *ts)
{
    return ts && ts->tv_nsec >= 0 && ts->tv_nsec < NSEC_PER_SEC;
}

/* Rounded up: a wait must never end before the time asked for. */
static int64_t timespec_us(const struct timespec *ts)
{
    int64_t us;
    if (__builtin_mul_overflow((int64_t)ts->tv_sec, USEC_PER_SEC, &us))
        return DUNEOS_WAIT_MAX_US;
    int64_t sub = (ts->tv_nsec + NSEC_PER_USEC - 1) / NSEC_PER_USEC;
    if (__builtin_add_overflow(us, sub, &us)) return DUNEOS_WAIT_MAX_US;
    return us;
}

int duneos_clock_supported(clockid_t clk)
{
    return clk == CLOCK_REALTIME || clk == CLOCK_MONOTONIC;
}

static int64_t clock_us(clockid_t clk, const duneos_clock_now_t *now)
{
    return clk == CLOCK_MONOTONIC ? now->mono_us : now->real_us;
}

int duneos_clock_wait_us(clockid_t clk, int flags, const struct timespec *req,
                         const duneos_clock_now_t *now, int64_t *wait_us)
{
    if (!wait_us || !now) return EINVAL;
    if (!duneos_clock_supported(clk)) return EINVAL;
    if (flags & ~TIMER_ABSTIME) return EINVAL;
    if (!timespec_valid(req)) return EINVAL;

    if (!(flags & TIMER_ABSTIME)) {
        if (req->tv_sec < 0) return EINVAL;
        *wait_us = timespec_us(req);
        return 0;
    }
    int64_t deadline = timespec_us(req);
    int64_t left = req->tv_sec < 0 ? 0 : deadline - clock_us(clk, now);
    if (left < 0) left = 0;
    *wait_us = left;
    return 0;
}

int duneos_cond_wait_us(clockid_t clk, const struct timespec *abstime,
                        const duneos_clock_now_t *now, int64_t *wait_us)
{
    return duneos_clock_wait_us(clk, TIMER_ABSTIME, abstime, now, wait_us);
}

void duneos_clock_deadline(clockid_t clk, const duneos_clock_now_t *now,
                           int64_t wait_us, struct timespec *out)
{
    int64_t at;
    if (__builtin_add_overflow(clock_us(clk, now), wait_us, &at)) at = INT64_MAX;
    out->tv_sec  = (time_t)(at / USEC_PER_SEC);
    out->tv_nsec = (long)(at % USEC_PER_SEC) * NSEC_PER_USEC;
}

int duneos_timespec_to_timeval(const struct timespec *ts, struct timeval *tv)
{
    if (!tv || !timespec_valid(ts) || ts->tv_sec < 0) return EINVAL;
    tv->tv_sec  = ts->tv_sec;
    tv->tv_usec = (suseconds_t)(ts->tv_nsec / NSEC_PER_USEC);
    return 0;
}
