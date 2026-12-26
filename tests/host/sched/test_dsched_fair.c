/* AC13 (SPEC-SCHED-01): the ordinary class, in virtual time. AC15 is checked at the end of every case. */
#include "class_test.h"

#define SLICE DSCHED_SLICE_US

extern const uint32_t dsched_class_wmult[40];

/* The rule of lib/sched/nice_table.py, in integers: weight = round(1024 * 1.25^-nice), table = round(2^32 / weight). */
static uint64_t rule_weight(int nice)
{
    uint64_t num = 1024, den = 1;
    for (int i = 0; i < (nice < 0 ? -nice : nice); i++) {
        if (nice > 0) {
            num *= 4;
            den *= 5;
        } else {
            num *= 5;
            den *= 4;
        }
    }
    return (2 * num + den) / (2 * den);
}

static void test_the_table_is_the_rule_of_one_step_in_five_quarters(void)
{
    CHECK_INT(rule_weight(0), 1024);
    CHECK_INT(rule_weight(5), 336);
    for (int n = -20; n < 20; n++) {
        uint64_t w = rule_weight(n);
        CHECK_INT(dsched_class_wmult[n + 20], (4294967296ull + w / 2) / w);
    }
    CHECK_INT(dsched_class_wmult[20], 1u << 22);
}

static dsched_task_t *spawn_ord(tasks_t *ts, const char *name, void (*fn)(void *), void *arg, int8_t nice)
{
    dsched_task_cfg_t c = cfg_of(name, fn, arg, DSCHED_LEVEL_ORDINARY, DSCHED_ORDINARY, 0);
    c.nice = nice;
    return tasks_add(ts, sim_spawn_cfg(&c));
}

static void test_two_nice_0_tasks_differ_by_at_most_one_slice(void)
{
    for (uint32_t seed = 1; seed <= 4; seed++) {
        tasks_t ts = { 0 };
        sim_begin(seed, NULL);
        dsched_task_t *a = spawn_ord(&ts, "a", spin_main, NULL, 0);
        dsched_task_t *b = spawn_ord(&ts, "b", spin_main, NULL, 0);
        sim_finish(10000000);
        uint64_t ca = dsched_task_consumed_us(a);
        uint64_t cb = dsched_task_consumed_us(b);
        CHECK(ca + SLICE >= cb && cb + SLICE >= ca);
        CHECK_INT(ca + cb, 10000000);
        check_accounting(&ts);
    }
}

static void test_nice_0_against_nice_5_splits_75_3_to_24_7(void)
{
    for (uint32_t seed = 1; seed <= 4; seed++) {
        tasks_t ts = { 0 };
        sim_begin(seed, NULL);
        dsched_task_t *a = spawn_ord(&ts, "nice0", spin_main, NULL, 0);
        dsched_task_t *b = spawn_ord(&ts, "nice5", spin_main, NULL, 5);
        sim_finish(10000000);
        uint64_t ca = dsched_task_consumed_us(a);
        uint64_t cb = dsched_task_consumed_us(b);
        CHECK_INT(ca + cb, 10000000);
        uint64_t permille = ca * 1000u / (ca + cb);
        CHECK(permille >= 743 && permille <= 763);
        if (permille < 743 || permille > 763) {
            fprintf(stderr, "  nice 0 got %llu per mille\n", (unsigned long long)permille);
        }
        check_accounting(&ts);
    }
}

static void test_the_weights_follow_nice_over_the_whole_range(void)
{
    tasks_t ts = { 0 };
    sim_begin(1, NULL);
    dsched_task_t *lo = spawn_ord(&ts, "nice-20", spin_main, NULL, -20);
    dsched_task_t *hi = spawn_ord(&ts, "nice19", spin_main, NULL, 19);
    sim_finish(20000000);
    uint64_t cl = dsched_task_consumed_us(lo);
    uint64_t ch = dsched_task_consumed_us(hi);
    CHECK_INT(cl + ch, 20000000);
    /* 88761 against 15: the light one still runs, a slice at a time. */
    CHECK(cl > 19900000u);
    CHECK(ch >= 1000u);
    check_accounting(&ts);
}

static uint64_t g_wake_at[64];
static uint64_t g_ran_at[64];
static unsigned g_wakes;

static void sleeper_main(void *arg)
{
    (void)arg;
    for (unsigned i = 0; i < 40; i++) {
        uint64_t due = sim_now() + 100000 + 1237u * i;
        dsched_sleep_until_us(due);
        g_wake_at[i] = due;
        g_ran_at[i] = sim_now();
        g_wakes = i + 1;
        sim_work(300);
    }
}

static void test_a_waking_sleeper_runs_within_one_slice_among_eight_computing_tasks(void)
{
    for (uint32_t seed = 1; seed <= 4; seed++) {
        tasks_t ts = { 0 };
        g_wakes = 0;
        sim_begin(seed, NULL);
        for (unsigned i = 0; i < 8; i++) {
            spawn_ord(&ts, "spin", spin_main, NULL, 0);
        }
        spawn_ord(&ts, "sleeper", sleeper_main, NULL, 0);
        sim_finish(6000000);
        CHECK_INT(g_wakes, 40);
        for (unsigned i = 0; i < g_wakes; i++) {
            CHECK(g_ran_at[i] >= g_wake_at[i] && g_ran_at[i] - g_wake_at[i] <= SLICE);
        }
        check_accounting(&ts);
    }
}

static volatile uint64_t g_late_work;

static void late_main(void *arg)
{
    (void)arg;
    dsched_sleep_us(10000000);
    for (;;) {
        sim_work(500);
        g_late_work = 1;
    }
}

static void test_after_ten_seconds_asleep_a_task_has_at_most_one_slice_of_credit(void)
{
    for (uint32_t seed = 1; seed <= 4; seed++) {
        tasks_t ts = { 0 };
        sim_begin(seed, NULL);
        dsched_task_t *a = spawn_ord(&ts, "a", spin_main, NULL, 0);
        dsched_task_t *b = spawn_ord(&ts, "b", spin_main, NULL, 0);
        dsched_task_t *l = spawn_ord(&ts, "late", late_main, NULL, 0);
        sim_finish(10000000 + 1);
        uint64_t before = dsched_task_consumed_us(l);
        sim_finish(10200000);
        uint64_t got = dsched_task_consumed_us(l) - before;
        /* A third of 200 ms, plus the one slice of credit; without the clamp it would take all of it. */
        CHECK(got >= 50000u && got <= 66667u + SLICE + 2000u);
        if (got < 50000u || got > 66667u + SLICE + 2000u) {
            fprintf(stderr, "  the late task got %llu us\n", (unsigned long long)got);
        }
        CHECK(dsched_task_consumed_us(a) > 4000000u && dsched_task_consumed_us(b) > 4000000u);
        check_accounting(&ts);
    }
}

static void test_the_order_survives_a_wrap_of_the_time_counter(void)
{
    for (uint32_t seed = 1; seed <= 4; seed++) {
        tasks_t ts = { 0 };
        sim_begin(seed, NULL);
        dsched_task_t *a = spawn_ord(&ts, "a", spin_main, NULL, 0);
        dsched_task_t *b = spawn_ord(&ts, "b", spin_main, NULL, 0);
        a->cls.vtime = UINT64_MAX - 200000u;
        b->cls.vtime = UINT64_MAX - 200000u;
        sim_finish(2000000);
        CHECK(a->cls.vtime < 2000000u && b->cls.vtime < 2000000u);
        uint64_t ca = dsched_task_consumed_us(a);
        uint64_t cb = dsched_task_consumed_us(b);
        CHECK(ca + SLICE >= cb && cb + SLICE >= ca);
        CHECK_INT(ca + cb, 2000000);
        check_accounting(&ts);
    }
}

int main(void)
{
    test_the_table_is_the_rule_of_one_step_in_five_quarters();
    test_two_nice_0_tasks_differ_by_at_most_one_slice();
    test_nice_0_against_nice_5_splits_75_3_to_24_7();
    test_the_weights_follow_nice_over_the_whole_range();
    test_a_waking_sleeper_runs_within_one_slice_among_eight_computing_tasks();
    test_after_ten_seconds_asleep_a_task_has_at_most_one_slice_of_credit();
    test_the_order_survives_a_wrap_of_the_time_counter();
    return t_report("test_dsched_fair") ? 1 : 0;
}
