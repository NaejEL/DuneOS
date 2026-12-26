/* AC14 and AC16 (SPEC-SCHED-01): placement of tasks on cores, and what a configuration resolves to.
 * AC15 is checked at the end of every simulator case. */
#include "class_test.h"

/* --- AC16 and the refusals of a configuration -------------------------------------------------- */

static void check_home(const dsched_task_cfg_t *cfg, unsigned home, bool any, uint8_t allowed)
{
    dsched_task_t t;
    memset(&t, 0, sizeof t);
    CHECK_INT(dsched_class_task_init(&t, cfg), 0);
    CHECK_INT(t.home, home);
    CHECK_INT(t.allowed, allowed);
    CHECK_INT((t.flags & DSCHED_TF_ANY) != 0, any);
}

static void test_every_spelling_of_a_core_resolves_on_one_core_to_core_0(void)
{
#if NC == 1
    static const int cores[4] = { DSCHED_CORE_ANY, 0, 5, -9 };
    for (unsigned i = 0; i < 4; i++) {
        for (unsigned role = 0; role < 2; role++) {
            dsched_task_cfg_t c = cfg_of("t", spin_main, NULL, 10, DSCHED_FIFO, cores[i]);
            c.role = (uint8_t)role;
            check_home(&c, 0, false, 1);
            c.allowed = 0xFF;
            check_home(&c, 0, false, 1);
        }
    }
    dsched_task_cfg_t any = cfg_of("t", spin_main, NULL, 10, DSCHED_FIFO, DSCHED_CORE_ANY);
    sim_begin(1, NULL);
    CHECK(sim_spawn_cfg(&any) != NULL);
#endif
}

static void test_the_home_comes_from_the_role_or_the_core_asked_for(void)
{
#if NC > 1
    dsched_task_cfg_t c = cfg_of("t", spin_main, NULL, 10, DSCHED_FIFO, DSCHED_CORE_ANY);
    uint8_t all = (uint8_t)((1u << NC) - 1u);
    c.role = DSCHED_ROLE_IO;
    check_home(&c, DSCHED_ROLE_CORE_IO, true, all);
    c.role = DSCHED_ROLE_APP;
    check_home(&c, DSCHED_ROLE_CORE_APP, true, all);
    c.core = 9;
    check_home(&c, DSCHED_ROLE_CORE_APP, true, all);
    c.core = 1;
    check_home(&c, 1, false, 2);
    c.core = 0;
    c.allowed = 3;
    check_home(&c, 0, true, 3);
#endif
}

static void test_a_configuration_the_core_cannot_honour_is_refused(void)
{
    dsched_task_t t;
    dsched_task_cfg_t c;

    c = cfg_of("t", spin_main, NULL, 3, DSCHED_ORDINARY, 0);
    CHECK_INT(dsched_class_task_init(&t, &c), -DSCHED_EINVAL);
    c = cfg_of("t", spin_main, NULL, DSCHED_LEVEL_ORDINARY, DSCHED_FIFO, 0);
    CHECK_INT(dsched_class_task_init(&t, &c), -DSCHED_EINVAL);
    c = cfg_of("t", spin_main, NULL, 0, DSCHED_FIFO, 0);
    CHECK_INT(dsched_class_task_init(&t, &c), -DSCHED_EINVAL);
    c = cfg_of("t", spin_main, NULL, 70, DSCHED_FIFO, 0);
    CHECK_INT(dsched_class_task_init(&t, &c), -DSCHED_EINVAL);
    c.budget_us = 2000000;
    CHECK_INT(dsched_class_task_init(&t, &c), -DSCHED_EINVAL);
    c.budget_us = 100;
    c.period_us = 50;
    CHECK_INT(dsched_class_task_init(&t, &c), -DSCHED_EINVAL);
    c = cfg_of("t", spin_main, NULL, 10, DSCHED_FIFO, 0);
    c.budget_us = 100;
    CHECK_INT(dsched_class_task_init(&t, &c), -DSCHED_EINVAL);
    c = cfg_of("t", spin_main, NULL, DSCHED_LEVEL_ORDINARY, DSCHED_ORDINARY, 0);
    c.nice = 20;
    CHECK_INT(dsched_class_task_init(&t, &c), -DSCHED_EINVAL);
    c.nice = -21;
    CHECK_INT(dsched_class_task_init(&t, &c), -DSCHED_EINVAL);
    c = cfg_of("t", spin_main, NULL, 10, DSCHED_FIFO, 0);
    c.allowed = 0x80;
    CHECK_INT(dsched_class_task_init(&t, &c), -DSCHED_EINVAL);
#if NC > 1
    c.allowed = 2;
    CHECK_INT(dsched_class_task_init(&t, &c), -DSCHED_EINVAL);
#endif
    c = cfg_of("t", spin_main, NULL, 70, DSCHED_RR, 0);
    c.budget_us = 100;
    CHECK_INT(dsched_class_task_init(&t, &c), 0);
    c = cfg_of("t", spin_main, NULL, DSCHED_LEVEL_ORDINARY, DSCHED_ORDINARY, 0);
    c.nice = -20;
    CHECK_INT(dsched_class_task_init(&t, &c), 0);
    c.nice = 19;
    CHECK_INT(dsched_class_task_init(&t, &c), 0);
}

/* --- AC14 --------------------------------------------------------------------------------------- */

#if NC > 1

typedef struct {
    int      core;
    uint64_t at;
    bool     ran;
} first_t;

static first_t g_x, g_y, g_p;

static void x_main(void *arg)
{
    (void)arg;
    g_x.core = (int)sim_core();
    g_x.at = sim_now();
    g_x.ran = true;
    for (;;) {
        sim_work(500);
    }
}

static void y_main(void *arg)
{
    (void)arg;
    g_y.core = (int)sim_core();
    g_y.at = sim_now();
    g_y.ran = true;
    for (;;) {
        sim_work(500);
    }
}

static void p_main(void *arg)
{
    (void)arg;
    dsched_sleep_until_us(10000);
    g_p.core = (int)sim_core();
    g_p.at = sim_now();
    g_p.ran = true;
    sim_work(2000);
}

static void spawner_main(void *arg)
{
    (void)arg;
    dsched_sleep_until_us(5000);
    dsched_task_cfg_t c = cfg_of("y", y_main, NULL, 10, DSCHED_FIFO, DSCHED_CORE_ANY);
    c.role = DSCHED_ROLE_IO;
    sim_spawn_cfg(&c);
}

static void test_a_ready_any_task_starts_on_an_idle_core_at_once_when_its_home_is_busy(void)
{
    for (uint32_t seed = 1; seed <= 8; seed++) {
        tasks_t ts = { 0 };
        memset(&g_x, 0, sizeof g_x);
        sim_begin(seed, NULL);
        tasks_add(&ts, sim_spawn("hog", spin_main, NULL, 20, DSCHED_FIFO, 0));
        dsched_task_cfg_t c = cfg_of("x", x_main, NULL, 10, DSCHED_FIFO, DSCHED_CORE_ANY);
        c.role = DSCHED_ROLE_IO;
        tasks_add(&ts, sim_spawn_cfg(&c));
        sim_finish(20000);
        CHECK(g_x.ran);
        CHECK_INT(g_x.at, 0);
        CHECK(g_x.core != 0);
        check_accounting(&ts);
    }
}

static void test_a_task_made_while_its_home_is_busy_starts_on_an_idle_core_at_once(void)
{
    for (uint32_t seed = 1; seed <= 8; seed++) {
        tasks_t ts = { 0 };
        memset(&g_y, 0, sizeof g_y);
        sim_begin(seed, NULL);
        tasks_add(&ts, sim_spawn("hog", spin_main, NULL, 20, DSCHED_FIFO, 0));
        tasks_add(&ts, sim_spawn("spawner", spawner_main, NULL, 30, DSCHED_FIFO, 0));
        sim_finish(20000);
        CHECK(g_y.ran);
        CHECK_INT(g_y.at, 5000);
        CHECK(g_y.core != 0);
    }
}

static void test_a_task_of_the_core_preempts_the_any_task_it_runs_for_another(void)
{
    for (uint32_t seed = 1; seed <= 8; seed++) {
        tasks_t ts = { 0 };
        memset(&g_x, 0, sizeof g_x);
        memset(&g_p, 0, sizeof g_p);
        sim_begin(seed, NULL);
        tasks_add(&ts, sim_spawn("hog", spin_main, NULL, 20, DSCHED_FIFO, 0));
        dsched_task_cfg_t c = cfg_of("x", x_main, NULL, 10, DSCHED_FIFO, DSCHED_CORE_ANY);
        c.role = DSCHED_ROLE_IO;
        dsched_task_t *x = tasks_add(&ts, sim_spawn_cfg(&c));
        tasks_add(&ts, sim_spawn("p", p_main, NULL, 5, DSCHED_FIFO, 1));
        sim_finish(9000);
        CHECK(g_x.ran);
        CHECK(g_x.core != 0);
        CHECK_INT(x->on_core != 0, 1);
        sim_finish(10001);
        CHECK(g_p.ran);
        CHECK_INT(g_p.at, 10000);
        CHECK_INT(g_p.core, 1);
        check_accounting(&ts);
    }
}

static unsigned g_seen[8];
static unsigned g_seen_total;

static void hopper_main(void *arg)
{
    uint32_t x = (uint32_t)(uintptr_t)arg * 2654435761u + 1u;
    for (unsigned i = 0; i < 400; i++) {
        x = x * 1664525u + 1013904223u;
        sim_work(100 + (x >> 20) % 1500u);
        g_seen[sim_core()]++;
        g_seen_total++;
        dsched_sleep_us(50 + (x >> 12) % 900u);
    }
}

static void test_a_task_is_never_seen_outside_its_allowed_set(void)
{
    for (uint32_t seed = 1; seed <= 8; seed++) {
        tasks_t ts = { 0 };
        memset(g_seen, 0, sizeof g_seen);
        g_seen_total = 0;
        sim_begin(seed, NULL);
        tasks_add(&ts, sim_spawn("hog0", spin_main, NULL, 20, DSCHED_FIFO, 0));
        for (uintptr_t i = 1; i <= 3; i++) {
            dsched_task_cfg_t c = cfg_of("hop", hopper_main, (void *)i, 10, DSCHED_FIFO, 0);
            c.allowed = 3;
            tasks_add(&ts, sim_spawn_cfg(&c));
        }
        sim_finish(4000000);
        CHECK_INT(g_seen_total, 1200);
        for (unsigned c = 2; c < NC; c++) {
            CHECK_INT(g_seen[c], 0);
        }
        CHECK(g_seen[1] > 0);
        check_accounting(&ts);
    }
}

static dsched_task_t *g_late;

static void late_ordinary_main(void *arg)
{
    (void)arg;
    for (;;) {
        sim_work(500);
    }
}

static void creator_main(void *arg)
{
    (void)arg;
    dsched_sleep_until_us(5000000);
    dsched_task_cfg_t c = cfg_of("late", late_ordinary_main, NULL, DSCHED_LEVEL_ORDINARY, DSCHED_ORDINARY, 0);
    c.allowed = 3;
    g_late = sim_spawn_cfg(&c);
}

static void test_a_task_that_moves_gets_at_most_one_slice_of_advantage(void)
{
    for (uint32_t seed = 1; seed <= 4; seed++) {
        tasks_t ts = { 0 };
        g_late = NULL;
        sim_begin(seed, NULL);
        dsched_task_t *a = tasks_add(&ts, sim_spawn("a", spin_main, NULL, DSCHED_LEVEL_ORDINARY, DSCHED_ORDINARY, 0));
        dsched_task_t *b = tasks_add(&ts, sim_spawn("b", spin_main, NULL, DSCHED_LEVEL_ORDINARY, DSCHED_ORDINARY, 0));
        tasks_add(&ts, sim_spawn("creator", creator_main, NULL, 30, DSCHED_FIFO, 0));
        sim_finish(5000001);
        CHECK(g_late != NULL);
        uint64_t va = a->cls.vtime;
        uint64_t vb = b->cls.vtime;
        uint64_t slow = (int64_t)(va - vb) < 0 ? va : vb;
        /* Born with a vtime of 0 among tasks that ran for 5 s: it may be ahead by one slice, not by 2.5 s. */
        CHECK((int64_t)(g_late->cls.vtime - (slow - DSCHED_SLICE_US - 15000u)) >= 0);
        tasks_add(&ts, g_late);
        sim_finish(5500000);
        check_accounting(&ts);
    }
}

#endif

int main(void)
{
    test_every_spelling_of_a_core_resolves_on_one_core_to_core_0();
    test_the_home_comes_from_the_role_or_the_core_asked_for();
    test_a_configuration_the_core_cannot_honour_is_refused();
#if NC > 1
    test_a_ready_any_task_starts_on_an_idle_core_at_once_when_its_home_is_busy();
    test_a_task_made_while_its_home_is_busy_starts_on_an_idle_core_at_once();
    test_a_task_of_the_core_preempts_the_any_task_it_runs_for_another();
    test_a_task_is_never_seen_outside_its_allowed_set();
    test_a_task_that_moves_gets_at_most_one_slice_of_advantage();
#endif
    return t_report("test_dsched_place") ? 1 : 0;
}
