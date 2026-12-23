/*
 * test_osal_utimer.c — the OSAL microsecond one-shot timer on the host backend
 * (WIFI-BLOB-02, AC8): it fires once after its delay, not before, not twice; a
 * stop before the deadline cancels it; a re-arm replaces the pending deadline.
 */
#include <errno.h>
#include <stdatomic.h>
#include <stdint.h>
#include <time.h>

#include "duneos/osal.h"
#include "tassert.h"

static atomic_int g_fired;
static atomic_int g_arg_seen;

static void on_fire(void *arg)
{
    atomic_store(&g_arg_seen, (int)(intptr_t)arg);
    atomic_fetch_add(&g_fired, 1);
}

static void nap_ms(long ms)
{
    struct timespec t = { .tv_sec = ms / 1000, .tv_nsec = (ms % 1000) * 1000000L };
    nanosleep(&t, NULL);
}

static long now_ms(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC_RAW, &t);
    return t.tv_sec * 1000L + t.tv_nsec / 1000000L;
}

/* A process stopped for a while must not turn into a failure: "fired" is waited for
 * with a deadline, and "not fired yet" is judged only while the measured time since
 * the arm is still short of the timer's deadline. */
#define WAIT_LIMIT_MS 5000
#define ATTEMPTS 50

static int wait_fired(int n)
{
    long end = now_ms() + WAIT_LIMIT_MS;
    while (atomic_load(&g_fired) < n && now_ms() < end)
        nap_ms(1);
    return atomic_load(&g_fired);
}

static void test_fires_once(void)
{
    atomic_store(&g_fired, 0);
    osal_utimer_t t = osal_utimer_create("t", on_fire, (void *)(intptr_t)7);
    CHECK(t != NULL);

    long t0 = now_ms();
    CHECK_INT(osal_utimer_start_once(t, 20000), 0);
    int early = atomic_load(&g_fired);
    if (now_ms() - t0 < 20)
        CHECK_INT(early, 0);
    CHECK_INT(wait_fired(1), 1);
    CHECK_INT(atomic_load(&g_arg_seen), 7);
    nap_ms(100);
    CHECK_INT(atomic_load(&g_fired), 1);

    osal_utimer_destroy(t);
}

static void test_stop_cancels(void)
{
    osal_utimer_t t = osal_utimer_create("t", on_fire, NULL);

    int judged = 0;
    for (int i = 0; i < ATTEMPTS && !judged; i++) {
        atomic_store(&g_fired, 0);
        long t0 = now_ms();
        CHECK_INT(osal_utimer_start_once(t, 100000), 0);
        CHECK_INT(osal_utimer_stop(t), 0);
        if (now_ms() - t0 >= 100)
            continue;
        nap_ms(200);
        CHECK_INT(atomic_load(&g_fired), 0);
        judged = 1;
    }
    CHECK(judged);
    CHECK_INT(osal_utimer_stop(t), 0);

    osal_utimer_destroy(t);
}

static void test_rearm_replaces_the_deadline(void)
{
    osal_utimer_t t = osal_utimer_create("t", on_fire, NULL);

    int judged = 0;
    for (int i = 0; i < ATTEMPTS && !judged; i++) {
        atomic_store(&g_fired, 0);
        long t0 = now_ms();
        CHECK_INT(osal_utimer_start_once(t, 30000), 0);
        CHECK_INT(osal_utimer_start_once(t, 150000), 0);
        if (now_ms() - t0 >= 30) {
            wait_fired(1);
            continue;
        }
        while (now_ms() - t0 < 80)
            nap_ms(1);
        int early = atomic_load(&g_fired);
        if (now_ms() - t0 >= 150) {
            wait_fired(1);
            continue;
        }
        CHECK_INT(early, 0);
        judged = 1;
    }
    CHECK(judged);
    CHECK_INT(wait_fired(1), 1);

    CHECK_INT(osal_utimer_start_once(t, 10000), 0);
    CHECK_INT(wait_fired(2), 2);

    osal_utimer_destroy(t);
}

static void test_guards(void)
{
    CHECK(osal_utimer_create("t", NULL, NULL) == NULL);
    CHECK_INT(osal_utimer_start_once(NULL, 1), -EINVAL);
    CHECK_INT(osal_utimer_stop(NULL), -EINVAL);
    osal_utimer_destroy(NULL);
}

int main(void)
{
    test_fires_once();
    test_stop_cancels();
    test_rearm_replaces_the_deadline();
    test_guards();
    return t_report("test_osal_utimer");
}
