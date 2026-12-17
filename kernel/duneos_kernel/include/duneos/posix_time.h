#pragma once

#include <stdint.h>
#include <sys/time.h>
#include <time.h>

/* The arithmetic behind clock_nanosleep() and the cond var timeouts, free of
 * the scheduler so a host test can drive it. Every function returns 0 or a
 * positive errno, the pthread convention, and writes the wait in microseconds
 * (saturated at DUNEOS_WAIT_MAX_US) to *wait_us. */

#define DUNEOS_WAIT_MAX_US INT64_MAX

/* Both clocks read at one instant, in microseconds. */
typedef struct {
    int64_t mono_us;
    int64_t real_us;
} duneos_clock_now_t;

/* True for the two clocks a wait can be measured against. */
int duneos_clock_supported(clockid_t clk);

/* clock_nanosleep(): flags 0 is a relative wait, TIMER_ABSTIME a deadline on
 * `clk`. EINVAL for an unknown clock, an unknown flag, tv_nsec outside
 * 0..999999999, or a negative relative tv_sec. A deadline already past, and a
 * relative wait of zero, give a wait of 0. */
int duneos_clock_wait_us(clockid_t clk, int flags, const struct timespec *req,
                         const duneos_clock_now_t *now, int64_t *wait_us);

/* pthread_cond_timedwait() on a cond created with `clk`: the same deadline
 * rules as TIMER_ABSTIME, so a CLOCK_MONOTONIC cond never reads real_us. */
int duneos_cond_wait_us(clockid_t clk, const struct timespec *abstime,
                        const duneos_clock_now_t *now, int64_t *wait_us);

/* The deadline `wait_us` from `now`, on clock `clk`, as a timespec. */
void duneos_clock_deadline(clockid_t clk, const duneos_clock_now_t *now,
                           int64_t wait_us, struct timespec *out);

/* clock_settime(CLOCK_REALTIME): the timeval that settimeofday() takes. EINVAL
 * for a NULL pointer, a negative tv_sec, or tv_nsec outside 0..999999999. */
int duneos_timespec_to_timeval(const struct timespec *ts, struct timeval *tv);
