/*
 * The radio release of drv_wifi.c off the caller's task. The fakes and helpers are test_drv_wifi.c's,
 * compiled here without HOST_WIFI_RELEASE_INLINE, so the shipped dispatch runs: the call that drops
 * the last hold returns at once and a kernel task spends the second the release takes.
 */
#define main drv_wifi_suite_main
#include "test_drv_wifi.c"
#undef main

static bool settle(unsigned max_ms)
{
    for (unsigned waited = 0; waited < max_ms; waited += 10) {
        if (!duneos_wifi_release_busy()) return true;
        usleep(10000);
    }
    return false;
}

static unsigned elapsed_ms(const struct timespec *a, const struct timespec *b)
{
    return (unsigned)((b->tv_sec - a->tv_sec) * 1000 + (b->tv_nsec - a->tv_nsec) / 1000000);
}

static void fresh(void)
{
    g.conn = CONN_OK;
    g.init_rc = 0;
    g.deinit_rc = 0;
    g.deinit_delay_ms = 0;
    set_mem(600 * KIB, 400 * KIB);
    for (int pid = 2; pid < 20; pid++) duneos_wifi_ap_reap(pid);
    CHECK(settle(3000));
    g.pid = 11;
}

/* A stop lands while the last holder is released: the stopping task is the one that dropped the
 * hold, and it must reach its safe point inside the grace, whatever the release takes. */
static void test_the_caller_returns_at_once_while_a_second_long_release_runs_elsewhere(void)
{
    fresh();
    CHECK_INT(duneos_wifi_init(), 0);
    int deinits = g.deinit_calls;
    g.deinit_delay_ms = 1000;

    struct timespec t0, t1;
    clock_gettime(CLOCK_MONOTONIC, &t0);
    duneos_wifi_ap_reap(11);
    clock_gettime(CLOCK_MONOTONIC, &t1);

    CHECK(elapsed_ms(&t0, &t1) < DUNEOS_STOP_GRACE_MS / 4);
    CHECK(duneos_wifi_release_busy());

    CHECK(settle(5000));
    CHECK_INT(g.deinit_calls, deinits + 1);
    CHECK(!pthread_equal(g.deinit_thread, pthread_self()));
    CHECK(station() == NULL);
    CHECK_INT(s_io_depth, 0);
    g.deinit_delay_ms = 0;
}

static void test_the_driver_is_released_afterwards_and_comes_back_on_the_next_use(void)
{
    fresh();
    CHECK_INT(duneos_wifi_init(), 0);
    int inits = g.init_calls;
    g.deinit_delay_ms = 200;
    duneos_wifi_ap_reap(11);
    CHECK(settle(3000));
    CHECK(g.deinitialised);

    g.deinit_delay_ms = 0;
    CHECK_INT(duneos_wifi_init(), 0);
    CHECK_INT(g.init_calls, inits + 1);
    CHECK(station() != NULL);
    duneos_wifi_ap_reap(11);
    CHECK(settle(3000));
}

static void test_requests_while_a_release_runs_release_once_and_leave_nothing_set(void)
{
    fresh();
    CHECK_INT(duneos_wifi_init(), 0);
    int deinits = g.deinit_calls;
    g.deinit_delay_ms = 300;
    duneos_wifi_ap_reap(11);
    duneos_wifi_ap_reap(11);
    duneos_wifi_raw_release();
    CHECK(settle(5000));
    CHECK_INT(g.deinit_calls, deinits + 1);
    CHECK(!duneos_wifi_release_busy());

    g.deinit_delay_ms = 0;
    CHECK_INT(duneos_wifi_init(), 0);
    CHECK(station() != NULL);
    duneos_wifi_ap_reap(11);
    CHECK(settle(3000));
}

static void test_a_stop_pending_in_the_caller_does_not_stop_the_release(void)
{
    fresh();
    CHECK_INT(duneos_wifi_init(), 0);
    int deinits = g.deinit_calls;
    g.deinit_delay_ms = 200;
    s_stop_pending = true;
    duneos_wifi_ap_reap(11);
    s_stop_pending = false;
    CHECK(settle(3000));
    CHECK_INT(g.deinit_calls, deinits + 1);
    CHECK(g.deinitialised);
    g.deinit_delay_ms = 0;
}

int main(void)
{
    lwip_sim.on_add = on_netif_add;
    test_the_caller_returns_at_once_while_a_second_long_release_runs_elsewhere();
    test_the_driver_is_released_afterwards_and_comes_back_on_the_next_use();
    test_requests_while_a_release_runs_release_once_and_leave_nothing_set();
    test_a_stop_pending_in_the_caller_does_not_stop_the_release();
    return t_report("test_wifi_release");
}
