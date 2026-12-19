#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "../harness/psx.h"

#define NSEC_PER_SEC 1000000000L

static long diff_ms(const struct timespec *a, const struct timespec *b)
{
    return (long)((b->tv_sec - a->tv_sec) * 1000L + (b->tv_nsec - a->tv_nsec) / 1000000L);
}

PSX_CASE(time_clock_read, "clock_gettime,clock_getres")
{
    struct timespec a, b, res;
    PSX_CHECK(clock_gettime(CLOCK_MONOTONIC, &a) == 0);
    PSX_CHECK(clock_gettime(CLOCK_MONOTONIC, &b) == 0);
    PSX_CHECK(b.tv_sec > a.tv_sec || (b.tv_sec == a.tv_sec && b.tv_nsec >= a.tv_nsec));
    PSX_CHECK(a.tv_nsec >= 0 && a.tv_nsec < NSEC_PER_SEC);
    PSX_CHECK(clock_gettime(CLOCK_REALTIME, &a) == 0);
    PSX_CHECK(a.tv_sec > 0);
    PSX_CHECK(clock_getres(CLOCK_MONOTONIC, &res) == 0);
    PSX_CHECK(res.tv_sec == 0 && res.tv_nsec > 0);
    PSX_CHECK(clock_getres(CLOCK_REALTIME, &res) == 0);
    PSX_CHECK(res.tv_sec == 0 && res.tv_nsec > 0);
    errno = 0;
    PSX_CHECK(clock_gettime((clockid_t)77, &a) == -1 && errno == EINVAL);
    return PSX_PASS;
}

PSX_CASE(time_settime_invalid, "clock_settime")
{
    struct timespec ts;
    PSX_REQUIRE(clock_gettime(CLOCK_MONOTONIC, &ts) == 0);
    errno = 0;
    PSX_CHECK(clock_settime(CLOCK_MONOTONIC, &ts) == -1 && errno == EINVAL);
    ts.tv_sec = 1;
    ts.tv_nsec = NSEC_PER_SEC;
    errno = 0;
    PSX_CHECK(clock_settime(CLOCK_REALTIME, &ts) == -1 && errno == EINVAL);
    return PSX_PASS;
}

PSX_CASE(time_settime_realtime, "clock_settime,clock_gettime")
{
    struct timespec before, moved, after;
    PSX_REQUIRE(clock_gettime(CLOCK_REALTIME, &before) == 0);
    if (!psx_clock_settable()) {
        errno = 0;
        PSX_CHECK(clock_settime(CLOCK_REALTIME, &before) == -1 && errno == EPERM);
        return PSX_PASS;
    }
    moved = before;
    moved.tv_sec += 3600;
    PSX_CHECK(clock_settime(CLOCK_REALTIME, &moved) == 0);
    PSX_CHECK(clock_gettime(CLOCK_REALTIME, &after) == 0);
    long jump = (long)(after.tv_sec - before.tv_sec);
    after.tv_sec -= 3600;
    PSX_CHECK(clock_settime(CLOCK_REALTIME, &after) == 0);
    PSX_CHECK(jump >= 3600 && jump < 3700);
    return PSX_PASS;
}

PSX_CASE(time_nanosleep, "nanosleep")
{
    struct timespec req = { 0, 80 * 1000000L }, t0, t1;
    clock_gettime(CLOCK_MONOTONIC, &t0);
    PSX_CHECK(nanosleep(&req, NULL) == 0);
    clock_gettime(CLOCK_MONOTONIC, &t1);
    long took = diff_ms(&t0, &t1);
    PSX_CHECK(took >= 70 && took < 1500);
    struct timespec rem = { 9, 9 };
    PSX_CHECK(nanosleep(&req, &rem) == 0);
    struct timespec bad = { 0, NSEC_PER_SEC };
    errno = 0;
    PSX_CHECK(nanosleep(&bad, NULL) == -1 && errno == EINVAL);
    bad.tv_nsec = -1;
    errno = 0;
    PSX_CHECK(nanosleep(&bad, NULL) == -1 && errno == EINVAL);
    return PSX_PASS;
}

PSX_CASE(time_clock_nanosleep, "clock_nanosleep,clock_gettime")
{
    struct timespec rel = { 0, 60 * 1000000L }, t0, t1, abs;
    clock_gettime(CLOCK_MONOTONIC, &t0);
    PSX_CHECK(clock_nanosleep(CLOCK_MONOTONIC, 0, &rel, NULL) == 0);
    clock_gettime(CLOCK_MONOTONIC, &t1);
    PSX_CHECK(diff_ms(&t0, &t1) >= 50 && diff_ms(&t0, &t1) < 1500);

    clock_gettime(CLOCK_MONOTONIC, &abs);
    abs.tv_nsec += 60 * 1000000L;
    if (abs.tv_nsec >= NSEC_PER_SEC) {
        abs.tv_sec++;
        abs.tv_nsec -= NSEC_PER_SEC;
    }
    PSX_CHECK(clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &abs, NULL) == 0);
    clock_gettime(CLOCK_MONOTONIC, &t1);
    PSX_CHECK(t1.tv_sec > abs.tv_sec || (t1.tv_sec == abs.tv_sec && t1.tv_nsec >= abs.tv_nsec));
    PSX_CHECK(clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &t0, NULL) == 0);
    PSX_CHECK(clock_nanosleep((clockid_t)77, 0, &rel, NULL) == EINVAL);
    return PSX_PASS;
}

PSX_CASE(time_sleep, "sleep")
{
    struct timespec t0, t1;
    clock_gettime(CLOCK_MONOTONIC, &t0);
    PSX_CHECK(sleep(1) == 0);
    clock_gettime(CLOCK_MONOTONIC, &t1);
    long took = diff_ms(&t0, &t1);
    PSX_CHECK(took >= 950 && took < 3000);
    PSX_CHECK(sleep(0) == 0);
    return PSX_PASS;
}

static const psx_case_t *const s_cases[] = {
    &psx_d_time_clock_read,
    &psx_d_time_settime_invalid,
    &psx_d_time_settime_realtime,
    &psx_d_time_nanosleep,
    &psx_d_time_clock_nanosleep,
    &psx_d_time_sleep,
};

PSX_MAIN("posixts_time", s_cases)
