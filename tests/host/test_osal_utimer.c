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

static void test_fires_once(void)
{
    atomic_store(&g_fired, 0);
    osal_utimer_t t = osal_utimer_create("t", on_fire, (void *)(intptr_t)7);
    CHECK(t != NULL);

    CHECK_INT(osal_utimer_start_once(t, 20000), 0);
    CHECK_INT(atomic_load(&g_fired), 0);
    nap_ms(150);
    CHECK_INT(atomic_load(&g_fired), 1);
    CHECK_INT(atomic_load(&g_arg_seen), 7);
    nap_ms(100);
    CHECK_INT(atomic_load(&g_fired), 1);

    osal_utimer_destroy(t);
}

static void test_stop_cancels(void)
{
    atomic_store(&g_fired, 0);
    osal_utimer_t t = osal_utimer_create("t", on_fire, NULL);

    CHECK_INT(osal_utimer_start_once(t, 100000), 0);
    CHECK_INT(osal_utimer_stop(t), 0);
    nap_ms(200);
    CHECK_INT(atomic_load(&g_fired), 0);
    CHECK_INT(osal_utimer_stop(t), 0);

    osal_utimer_destroy(t);
}

static void test_rearm_replaces_the_deadline(void)
{
    atomic_store(&g_fired, 0);
    osal_utimer_t t = osal_utimer_create("t", on_fire, NULL);

    CHECK_INT(osal_utimer_start_once(t, 30000), 0);
    CHECK_INT(osal_utimer_start_once(t, 150000), 0);
    nap_ms(80);
    CHECK_INT(atomic_load(&g_fired), 0);
    nap_ms(250);
    CHECK_INT(atomic_load(&g_fired), 1);

    CHECK_INT(osal_utimer_start_once(t, 10000), 0);
    nap_ms(100);
    CHECK_INT(atomic_load(&g_fired), 2);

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
