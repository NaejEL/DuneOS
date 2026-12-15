/*
 * SETTINGS-06 AC3 — the validation behind the exported settimeofday(),
 * compiled from the shipped kernel source with the clock setter stubbed.
 */

#include <errno.h>
#include <stdbool.h>

#include "duneos/settime.h"
#include "tassert.h"

static int  g_set_calls;
static long g_set_sec;
static bool g_ptr_ok;

static bool stub_ptr_ok(const void *p, size_t len) { (void)p; (void)len; return g_ptr_ok; }

static int stub_set(const struct timeval *tv)
{
    g_set_calls++;
    g_set_sec = (long)tv->tv_sec;
    return 0;
}

static void reset(void) { g_set_calls = 0; g_set_sec = 0; g_ptr_ok = true; errno = 0; }

static void test_valid(void)
{
    reset();
    struct timeval tv = { .tv_sec = 1767225600, .tv_usec = 0 };
    CHECK_INT(duneos_settime_apply(&tv, NULL, stub_ptr_ok, stub_set), 0);
    CHECK_INT(g_set_calls, 1);
    CHECK_INT(g_set_sec, 1767225600L);
}

static void test_bad_usec(void)
{
    int bad[] = { -1, 1000000 };
    for (unsigned i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
        reset();
        struct timeval tv = { .tv_sec = 1767225600, .tv_usec = bad[i] };
        CHECK_INT(duneos_settime_apply(&tv, NULL, stub_ptr_ok, stub_set), -1);
        CHECK_INT(errno, EINVAL);
        CHECK_INT(g_set_calls, 0);
    }
}

static void test_null(void)
{
    reset();
    CHECK_INT(duneos_settime_apply(NULL, NULL, stub_ptr_ok, stub_set), -1);
    CHECK_INT(errno, EINVAL);
    CHECK_INT(g_set_calls, 0);
}

static void test_fault(void)
{
    reset();
    g_ptr_ok = false;
    struct timeval tv = { .tv_sec = 1767225600, .tv_usec = 0 };
    CHECK_INT(duneos_settime_apply(&tv, NULL, stub_ptr_ok, stub_set), -1);
    CHECK_INT(errno, EFAULT);
    CHECK_INT(g_set_calls, 0);
}

static void test_negative_sec(void)
{
    reset();
    struct timeval tv = { .tv_sec = -5, .tv_usec = 0 };
    CHECK_INT(duneos_settime_apply(&tv, NULL, stub_ptr_ok, stub_set), -1);
    CHECK_INT(errno, EINVAL);
    CHECK_INT(g_set_calls, 0);
}

static void test_tz_ignored(void)
{
    reset();
    struct timeval tv = { .tv_sec = 1767225600, .tv_usec = 5 };
    int tz[2] = { 0x7fffffff, 0x7fffffff };
    CHECK_INT(duneos_settime_apply(&tv, tz, stub_ptr_ok, stub_set), 0);
    CHECK_INT(g_set_calls, 1);
}

int main(void)
{
    test_valid();
    test_bad_usec();
    test_null();
    test_fault();
    test_negative_sec();
    test_tz_ignored();
    return t_report("test_settime");
}
