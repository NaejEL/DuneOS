/*
 * POSIX-03 AC6 and AC7 — the arithmetic behind clock_nanosleep() and the cond
 * var timeouts, compiled from the shipped kernel source.
 */

#include <errno.h>
#include <stdint.h>

#include "duneos/posix_time.h"
#include "tassert.h"

#define USEC 1000000LL

static const duneos_clock_now_t NOW = { .mono_us = 5000 * USEC, .real_us = 1700000000LL * USEC };

static struct timespec ts(long sec, long nsec)
{
    return (struct timespec){ .tv_sec = sec, .tv_nsec = nsec };
}

static void test_relative(void)
{
    int64_t us = -1;
    struct timespec half = ts(1, 500000000L);
    CHECK_INT(duneos_clock_wait_us(CLOCK_MONOTONIC, 0, &half, &NOW, &us), 0);
    CHECK_INT(us, 1500000);

    struct timespec zero = ts(0, 0);
    CHECK_INT(duneos_clock_wait_us(CLOCK_REALTIME, 0, &zero, &NOW, &us), 0);
    CHECK_INT(us, 0);

    struct timespec up = ts(0, 1);
    CHECK_INT(duneos_clock_wait_us(CLOCK_MONOTONIC, 0, &up, &NOW, &us), 0);
    CHECK_INT(us, 1);
}

static void test_absolute(void)
{
    int64_t us = -1;
    struct timespec past = ts(4000, 0);
    CHECK_INT(duneos_clock_wait_us(CLOCK_MONOTONIC, TIMER_ABSTIME, &past, &NOW, &us), 0);
    CHECK_INT(us, 0);

    struct timespec later = ts(5000, 300000000L);
    CHECK_INT(duneos_clock_wait_us(CLOCK_MONOTONIC, TIMER_ABSTIME, &later, &NOW, &us), 0);
    CHECK_INT(us, 300000);

    struct timespec real = ts(1700000002L, 0);
    CHECK_INT(duneos_clock_wait_us(CLOCK_REALTIME, TIMER_ABSTIME, &real, &NOW, &us), 0);
    CHECK_INT(us, 2 * USEC);
    duneos_clock_now_t jumped = NOW;
    jumped.real_us += 3600 * USEC;
    CHECK_INT(duneos_clock_wait_us(CLOCK_REALTIME, TIMER_ABSTIME, &real, &jumped, &us), 0);
    CHECK_INT(us, 0);
}

static void test_errors(void)
{
    int64_t us = 7;
    struct timespec big = ts(0, 1000000000L);
    struct timespec neg = ts(0, -1);
    struct timespec ok = ts(1, 0);
    struct timespec negsec = ts(-1, 0);
    CHECK_INT(duneos_clock_wait_us(CLOCK_MONOTONIC, 0, &big, &NOW, &us), EINVAL);
    CHECK_INT(duneos_clock_wait_us(CLOCK_MONOTONIC, 0, &neg, &NOW, &us), EINVAL);
    CHECK_INT(duneos_clock_wait_us(CLOCK_MONOTONIC, 0, &negsec, &NOW, &us), EINVAL);
    CHECK_INT(duneos_clock_wait_us((clockid_t)99, 0, &ok, &NOW, &us), EINVAL);
    CHECK_INT(duneos_clock_wait_us(CLOCK_MONOTONIC, 0x100, &ok, &NOW, &us), EINVAL);
    CHECK_INT(duneos_clock_wait_us(CLOCK_MONOTONIC, 0, NULL, &NOW, &us), EINVAL);
    CHECK_INT(us, 7);
    CHECK_INT(duneos_clock_supported(CLOCK_REALTIME), 1);
    CHECK_INT(duneos_clock_supported(CLOCK_MONOTONIC), 1);
    CHECK_INT(duneos_clock_supported((clockid_t)99), 0);
}

static void test_saturation(void)
{
    int64_t us = 0;
    struct timespec huge = ts(INT64_MAX / USEC + 5, 0);
    CHECK_INT(duneos_clock_wait_us(CLOCK_MONOTONIC, 0, &huge, &NOW, &us), 0);
    CHECK(us == DUNEOS_WAIT_MAX_US);
}

static void test_cond_monotonic_ignores_the_wall_clock(void)
{
    struct timespec deadline = ts(5000 + 2, 0);
    int64_t before = -1, after = -1;
    duneos_clock_now_t shifted = NOW;
    shifted.real_us += 3600 * USEC;
    CHECK_INT(duneos_cond_wait_us(CLOCK_MONOTONIC, &deadline, &NOW, &before), 0);
    CHECK_INT(duneos_cond_wait_us(CLOCK_MONOTONIC, &deadline, &shifted, &after), 0);
    CHECK_INT(before, 2 * USEC);
    CHECK_INT(after, before);

    struct timespec real_deadline = ts(1700000002L, 0);
    CHECK_INT(duneos_cond_wait_us(CLOCK_REALTIME, &real_deadline, &NOW, &before), 0);
    CHECK_INT(duneos_cond_wait_us(CLOCK_REALTIME, &real_deadline, &shifted, &after), 0);
    CHECK_INT(before, 2 * USEC);
    CHECK_INT(after, 0);
    CHECK_INT(duneos_cond_wait_us((clockid_t)99, &deadline, &NOW, &before), EINVAL);
}

static void test_deadline(void)
{
    struct timespec out;
    duneos_clock_deadline(CLOCK_MONOTONIC, &NOW, 1500000, &out);
    CHECK_INT(out.tv_sec, 5001);
    CHECK_INT(out.tv_nsec, 500000000L);
    duneos_clock_deadline(CLOCK_REALTIME, &NOW, 0, &out);
    CHECK_INT(out.tv_sec, 1700000000L);
    CHECK_INT(out.tv_nsec, 0);
}

static void test_timespec_to_timeval(void)
{
    struct timeval tv;
    struct timespec ok = ts(1700000000L, 123456789L);
    CHECK_INT(duneos_timespec_to_timeval(&ok, &tv), 0);
    CHECK_INT(tv.tv_sec, 1700000000L);
    CHECK_INT(tv.tv_usec, 123456);
    struct timespec bad = ts(0, 1000000000L);
    CHECK_INT(duneos_timespec_to_timeval(&bad, &tv), EINVAL);
    struct timespec neg = ts(-1, 0);
    CHECK_INT(duneos_timespec_to_timeval(&neg, &tv), EINVAL);
    CHECK_INT(duneos_timespec_to_timeval(NULL, &tv), EINVAL);
}

int main(void)
{
    test_relative();
    test_absolute();
    test_errors();
    test_saturation();
    test_cond_monotonic_ignores_the_wall_clock();
    test_deadline();
    test_timespec_to_timeval();
    return t_report("test_posix_time");
}
