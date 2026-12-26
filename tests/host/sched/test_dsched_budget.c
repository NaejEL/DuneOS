/* AC12 (SPEC-SCHED-01): budgets, in virtual time. AC15 is checked at the end of every case. */
#include "class_test.h"

static unsigned       g_hook_calls;
static uint64_t       g_hook_at[512];
static dsched_task_t *g_hook_task;

static void on_overrun(dsched_task_t *t)
{
    /* Called with the lock released: taking it here would be a violation of the simulator if it were held. */
    dsched_irq_t s = dsched_lock();
    dsched_unlock(s);
    if (g_hook_calls < 512u) {
        g_hook_at[g_hook_calls] = sim_now();
    }
    g_hook_calls++;
    g_hook_task = t;
}

static const dsched_hooks_t hooks = { .budget_overrun = on_overrun };

static void begin(uint32_t seed)
{
    g_hook_calls = 0;
    g_hook_task = NULL;
    sim_begin(seed, &hooks);
}

static dsched_task_t *spawn_hard(tasks_t *ts, dsched_policy_t pol, uint8_t level, uint32_t budget, uint32_t period)
{
    dsched_task_cfg_t c = cfg_of("hard", spin_main, NULL, level, pol, 0);
    c.budget_us = budget;
    c.period_us = period;
    return tasks_add(ts, sim_spawn_cfg(&c));
}

static dsched_task_t *spawn_ord(tasks_t *ts)
{
    return tasks_add(ts, sim_spawn("ord", spin_main, NULL, DSCHED_LEVEL_ORDINARY, DSCHED_ORDINARY, 0));
}

static void near(uint64_t got, uint64_t want, uint64_t tol, const char *what)
{
    bool ok = got + tol >= want && got <= want + tol;
    CHECK(ok);
    if (!ok) {
        fprintf(stderr, "  %s: %llu us, wanted %llu +- %llu\n", what, (unsigned long long)got,
                (unsigned long long)want, (unsigned long long)tol);
    }
}

static void test_a_fifo_task_that_never_sleeps_gets_950_ms_of_each_second(void)
{
    for (uint32_t seed = 1; seed <= 4; seed++) {
        tasks_t ts = { 0 };
        begin(seed);
        dsched_task_t *h = spawn_hard(&ts, DSCHED_FIFO, 70, 950000, 1000000);
        dsched_task_t *o = spawn_ord(&ts);
        for (unsigned sec = 1; sec <= 3; sec++) {
            sim_finish((uint64_t)sec * 1000000u);
            near(dsched_task_consumed_us(h), (uint64_t)sec * 950000u, DSCHED_SLICE_US, "hard");
            near(dsched_task_consumed_us(o), (uint64_t)sec * 50000u, DSCHED_SLICE_US, "ordinary");
        }
        CHECK_INT(g_hook_calls, 3);
        CHECK_INT(dsched_task_overruns(h), 3);
        CHECK(g_hook_task == h);
        check_accounting(&ts);
    }
}

static void test_a_two_ms_budget_per_ten_ms_demotes_at_two_ms_and_promotes_at_the_period(void)
{
    for (uint32_t seed = 1; seed <= 4; seed++) {
        tasks_t ts = { 0 };
        begin(seed);
        dsched_task_t *h = spawn_hard(&ts, DSCHED_RR, 70, 2000, 10000);
        spawn_ord(&ts);
        sim_finish(5000);
        CHECK_INT(h->level, DSCHED_LEVEL_ORDINARY);
        CHECK_INT(h->policy, DSCHED_ORDINARY);
        CHECK_INT(dsched_task_consumed_us(h), 2000);
        sim_finish(10001);
        CHECK_INT(h->level, 70);
        CHECK_INT(h->policy, DSCHED_RR);
        sim_finish(1000000);
        near(dsched_task_consumed_us(h), 200000, 2000, "hard");
        CHECK_INT(g_hook_calls, 100);
        CHECK_INT(dsched_task_overruns(h), 100);
        CHECK(g_hook_calls >= 3 && g_hook_at[0] == 2000 && g_hook_at[1] == 12000 && g_hook_at[2] == 22000);
        check_accounting(&ts);
    }
}

static void test_the_hook_is_called_once_per_overrun_without_the_lock(void)
{
    tasks_t ts = { 0 };
    begin(1);
    dsched_task_t *h = spawn_hard(&ts, DSCHED_FIFO, 80, 3000, 20000);
    sim_finish(500000);
    CHECK_INT(g_hook_calls, dsched_task_overruns(h));
    CHECK_INT(g_hook_calls, 25);
    check_accounting(&ts);
}

static void test_a_trusted_level_is_never_demoted(void)
{
    static const uint8_t levels[3] = { 10, 40, 130 };
    for (unsigned i = 0; i < 3; i++) {
        tasks_t ts = { 0 };
        begin(1);
        dsched_task_t *t = tasks_add(&ts, sim_spawn("trusted", spin_main, NULL, levels[i], DSCHED_FIFO, 0));
        spawn_ord(&ts);
        sim_finish(3000000);
        CHECK_INT(dsched_task_consumed_us(t), 3000000);
        CHECK_INT(dsched_task_overruns(t), 0);
        CHECK_INT(t->level, levels[i]);
        CHECK_INT(g_hook_calls, 0);
        check_accounting(&ts);
    }
}

static void bursty_main(void *arg)
{
    (void)arg;
    for (;;) {
        sim_work(20000);
        dsched_sleep_us(80000);
    }
}

static void test_a_task_that_sleeps_spends_one_budget_for_all_its_bursts_of_a_window(void)
{
    for (uint32_t seed = 1; seed <= 4; seed++) {
        tasks_t ts = { 0 };
        begin(seed);
        dsched_task_cfg_t c = cfg_of("bursty", bursty_main, NULL, 70, DSCHED_FIFO, 0);
        c.budget_us = 100000;
        c.period_us = 1000000;
        dsched_task_t *h = tasks_add(&ts, sim_spawn_cfg(&c));
        spawn_ord(&ts);
        sim_finish(1000000);
        near(dsched_task_consumed_us(h), 100000, DSCHED_SLICE_US, "first window");
        CHECK_INT(g_hook_calls, 1);
        sim_finish(2000000);
        near(dsched_task_consumed_us(h), 200000, DSCHED_SLICE_US, "second window");
        CHECK_INT(g_hook_calls, 2);
        check_accounting(&ts);
    }
}

static uint64_t g_work1;
static uint64_t g_sleep;
static volatile int g_after;

static void napper_main(void *arg)
{
    (void)arg;
    sim_work(g_work1);
    dsched_sleep_us(g_sleep);
    sim_work(50000);
    g_after = 1;
    for (;;) {
        dsched_sleep_us(1000000000);
    }
}

/* A window that ended while the task slept is over, whatever the width of the stored end: after 30, 36 (more
 * than 2^31 us), 72 and 100 minutes the budget is whole again and a demotion is lifted. */
static void test_a_task_asleep_for_hours_comes_back_with_a_whole_budget(void)
{
    static const unsigned minutes[4] = { 30, 36, 72, 100 };
    for (unsigned m = 0; m < 4; m++) {
        for (unsigned demoted = 0; demoted < 2; demoted++) {
            tasks_t ts = { 0 };
            begin(1);
            g_after = 0;
            g_work1 = demoted ? 150000u : 90000u;
            g_sleep = (uint64_t)minutes[m] * 60u * 1000000u;
            dsched_task_cfg_t c = cfg_of("napper", napper_main, NULL, 70, DSCHED_FIFO, 0);
            c.budget_us = 100000;
            c.period_us = 1000000;
            dsched_task_t *h = tasks_add(&ts, sim_spawn_cfg(&c));
            sim_finish(g_sleep + 2000000u);
            CHECK(g_after == 1);
            CHECK_INT(dsched_task_consumed_us(h), g_work1 + 50000u);
            CHECK_INT(h->level, 70);
            CHECK_INT(h->policy, DSCHED_FIFO);
            CHECK_INT(dsched_task_overruns(h), demoted);
            CHECK_INT(g_hook_calls, demoted);
            check_accounting(&ts);
        }
    }
}

int main(void)
{
    test_a_task_asleep_for_hours_comes_back_with_a_whole_budget();
    test_a_fifo_task_that_never_sleeps_gets_950_ms_of_each_second();
    test_a_two_ms_budget_per_ten_ms_demotes_at_two_ms_and_promotes_at_the_period();
    test_the_hook_is_called_once_per_overrun_without_the_lock();
    test_a_trusted_level_is_never_demoted();
    test_a_task_that_sleeps_spends_one_budget_for_all_its_bursts_of_a_window();
    return t_report("test_dsched_budget") ? 1 : 0;
}
