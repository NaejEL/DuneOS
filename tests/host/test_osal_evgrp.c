/*
 * test_osal_evgrp.c — the OSAL event group on the host backend (WIFI-BLOB-02, AC8).
 *
 * Bits set, cleared and read back; a wait with a timeout that expires, one that
 * a later set satisfies, wait_all against wait_any, clear_on_exit, and the
 * argument guards. Every wait is bounded.
 */
#include <errno.h>
#include <pthread.h>
#include <stdint.h>
#include <time.h>

#include "duneos/osal.h"
#include "tassert.h"

static void nap_ms(long ms)
{
    struct timespec t = { .tv_sec = 0, .tv_nsec = ms * 1000000L };
    nanosleep(&t, NULL);
}

static void test_set_clear_get(void)
{
    osal_evgrp_t g = osal_evgrp_create();
    uint32_t bits = 99;
    CHECK(g != NULL);

    CHECK_INT(osal_evgrp_get(g, &bits), 0);
    CHECK_INT(bits, 0);
    CHECK_INT(osal_evgrp_set(g, 0x5), 0);
    CHECK_INT(osal_evgrp_set(g, 0x2), 0);
    CHECK_INT(osal_evgrp_get(g, &bits), 0);
    CHECK_INT(bits, 0x7);
    CHECK_INT(osal_evgrp_clear(g, 0x1), 0);
    CHECK_INT(osal_evgrp_get(g, &bits), 0);
    CHECK_INT(bits, 0x6);

    osal_evgrp_destroy(g);
}

static void test_wait_times_out(void)
{
    osal_evgrp_t g = osal_evgrp_create();
    uint32_t bits = 0;

    CHECK_INT(osal_evgrp_wait(g, 0x1, false, false, 30, &bits), -ETIMEDOUT);
    CHECK_INT(bits, 0);

    CHECK_INT(osal_evgrp_set(g, 0x2), 0);
    CHECK_INT(osal_evgrp_wait(g, 0x1, false, false, 0, &bits), -ETIMEDOUT);
    CHECK_INT(bits, 0x2);

    osal_evgrp_destroy(g);
}

static void test_any_versus_all(void)
{
    osal_evgrp_t g = osal_evgrp_create();
    uint32_t bits = 0;

    CHECK_INT(osal_evgrp_set(g, 0x1), 0);
    CHECK_INT(osal_evgrp_wait(g, 0x3, false, false, 0, &bits), 0);
    CHECK_INT(osal_evgrp_wait(g, 0x3, false, true, 10, &bits), -ETIMEDOUT);
    CHECK_INT(osal_evgrp_set(g, 0x2), 0);
    CHECK_INT(osal_evgrp_wait(g, 0x3, false, true, 0, &bits), 0);
    CHECK_INT(bits, 0x3);

    osal_evgrp_destroy(g);
}

static void test_clear_on_exit(void)
{
    osal_evgrp_t g = osal_evgrp_create();
    uint32_t bits = 0;

    CHECK_INT(osal_evgrp_set(g, 0x5), 0);
    CHECK_INT(osal_evgrp_wait(g, 0x1, true, false, 0, &bits), 0);
    CHECK_INT(bits, 0x5);
    CHECK_INT(osal_evgrp_get(g, &bits), 0);
    CHECK_INT(bits, 0x4);

    osal_evgrp_destroy(g);
}

static osal_evgrp_t g_wait_grp;
static int          g_wait_rc = 123;
static uint32_t     g_wait_bits;

static void *waiter(void *arg)
{
    (void)arg;
    g_wait_rc = osal_evgrp_wait(g_wait_grp, 0x8, true, true, 5000, &g_wait_bits);
    return NULL;
}

static void test_wait_wakes_on_set(void)
{
    g_wait_grp = osal_evgrp_create();
    pthread_t th;
    CHECK_INT(pthread_create(&th, NULL, waiter, NULL), 0);

    nap_ms(20);
    CHECK_INT(osal_evgrp_set(g_wait_grp, 0x8), 0);
    CHECK_INT(pthread_join(th, NULL), 0);
    CHECK_INT(g_wait_rc, 0);
    CHECK_INT(g_wait_bits & 0x8, 0x8);

    uint32_t now = 99;
    CHECK_INT(osal_evgrp_get(g_wait_grp, &now), 0);
    CHECK_INT(now, 0);
    osal_evgrp_destroy(g_wait_grp);
}

static void test_isr_set_reports_no_wake(void)
{
    osal_evgrp_t g = osal_evgrp_create();
    bool woken = true;
    uint32_t bits = 0;

    CHECK_INT(osal_evgrp_set_from_isr(g, 0x10, &woken), 0);
    CHECK(!woken);
    CHECK_INT(osal_evgrp_get(g, &bits), 0);
    CHECK_INT(bits, 0x10);

    osal_evgrp_destroy(g);
}

static void test_guards(void)
{
    osal_evgrp_t g = osal_evgrp_create();
    uint32_t bits = 0;

    CHECK_INT(osal_evgrp_set(NULL, 1), -EINVAL);
    CHECK_INT(osal_evgrp_set(g, 0x01000000u), -EINVAL);
    CHECK_INT(osal_evgrp_clear(g, 0x80000000u), -EINVAL);
    CHECK_INT(osal_evgrp_wait(g, 0, false, false, 0, &bits), -EINVAL);
    CHECK_INT(osal_evgrp_wait(NULL, 1, false, false, 0, &bits), -EINVAL);
    CHECK_INT(osal_evgrp_get(g, NULL), -EINVAL);

    osal_evgrp_destroy(g);
    osal_evgrp_destroy(NULL);
}

int main(void)
{
    test_set_clear_get();
    test_wait_times_out();
    test_any_versus_all();
    test_clear_on_exit();
    test_wait_wakes_on_set();
    test_isr_set_reports_no_wake();
    test_guards();
    return t_report("test_osal_evgrp");
}
