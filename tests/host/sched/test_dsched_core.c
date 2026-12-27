/* AC2 (SPEC-SCHED-01): fixed priorities, FIFO, RR, mixed levels, wait lists, placement of one task. */
#include "sched_test.h"

typedef struct { seq_t *s; int id; uint64_t work; } job_t;

static void job_main(void *a)
{
    job_t *j = a;
    seq_add(j->s, j->id);
    if (j->work != 0) {
        sim_work(j->work);
    }
}

static void test_levels_run_highest_first(void)
{
    static const uint8_t lv[4] = { 5, 20, 12, 20 };
    static const int want[4] = { 1, 3, 2, 0 };
    for (uint32_t seed = 1; seed <= SEEDS; seed++) {
        seq_t s = { { 0 }, 0, { 0 } };
        job_t j[4];
        sim_begin(seed, NULL);
        for (int i = 0; i < 4; i++) {
            j[i] = (job_t){ &s, i, 0 };
            CHECK(sim_spawn("j", job_main, &j[i], lv[i], DSCHED_FIFO, 0) != NULL);
        }
        sim_finish(1000);
        CHECK_INT(s.n, 4);
        for (unsigned i = 0; i < s.n && i < 4; i++) {
            CHECK_INT(s.v[i], want[i]);
        }
    }
}

typedef struct { seq_t *s; } fifo_t;

static void fifo_hi(void *a)
{
    fifo_t *f = a;
    dsched_sleep_us(1000);
    seq_add(f->s, 100);
}

static void fifo_x(void *a)
{
    fifo_t *f = a;
    seq_add(f->s, 1);
    sim_work(5000);
    seq_add(f->s, 2);
}

static void fifo_y(void *a)
{
    fifo_t *f = a;
    seq_add(f->s, 3);
}

static void test_fifo_keeps_its_place_when_preempted(void)
{
    for (uint32_t seed = 1; seed <= SEEDS; seed++) {
        seq_t s = { { 0 }, 0, { 0 } };
        fifo_t f = { &s };
        sim_begin(seed, NULL);
        sim_spawn("hi", fifo_hi, &f, 20, DSCHED_FIFO, 0);
        sim_spawn("x", fifo_x, &f, 10, DSCHED_FIFO, 0);
        sim_spawn("y", fifo_y, &f, 10, DSCHED_FIFO, 0);
        sim_finish(20000);
        static const int want[4] = { 1, 100, 2, 3 };
        CHECK_INT(s.n, 4);
        for (unsigned i = 0; i < s.n && i < 4; i++) {
            CHECK_INT(s.v[i], want[i]);
        }
        CHECK_INT(s.at[1], 1000);
        CHECK_INT(s.at[2], 5000);
    }
}

typedef struct { seq_t *s; int id; } rr_t;

static void rr_main(void *a)
{
    rr_t *r = a;
    for (int i = 0; i < 35; i++) {
        seq_add(r->s, r->id);
        sim_work(1000);
    }
}

static void test_rr_rotates_at_the_end_of_its_slice(void)
{
    for (uint32_t seed = 1; seed <= SEEDS; seed++) {
        seq_t s = { { 0 }, 0, { 0 } };
        rr_t a = { &s, 0 }, b = { &s, 1 };
        sim_begin(seed, NULL);
        sim_spawn("a", rr_main, &a, 10, DSCHED_RR, 0);
        sim_spawn("b", rr_main, &b, 10, DSCHED_RR, 0);
        sim_finish(200000);
        CHECK_INT(s.n, 70);
        for (unsigned i = 0; i < s.n; i++) {
            unsigned phase = i < 60 ? (i / 10) % 2 : (i < 65 ? 0 : 1);
            CHECK_INT(s.v[i], (int)phase);
        }
        CHECK_INT(s.at[10], 10000);
        CHECK_INT(s.at[20], 20000);
    }
}

static void test_a_lone_rr_task_is_never_cut_short(void)
{
    seq_t s = { { 0 }, 0, { 0 } };
    rr_t a = { &s, 0 };
    sim_begin(1, NULL);
    sim_spawn("a", rr_main, &a, 10, DSCHED_RR, 0);
    sim_finish(100000);
    CHECK_INT(s.n, 35);
    CHECK_INT(dsched_stats().timer_irqs, 0);
}

static void test_a_hundred_tasks_at_mixed_levels(void)
{
    for (uint32_t seed = 1; seed <= 8; seed++) {
        seq_t s = { { 0 }, 0, { 0 } };
        job_t j[100];
        uint8_t lv[100];
        uint32_t x = seed * 2654435761u;
        sim_begin(seed, NULL);
        for (int i = 0; i < 100; i++) {
            x = x * 1664525u + 1013904223u;
            lv[i] = (uint8_t)(2u + (x >> 16) % 30u);
            j[i] = (job_t){ &s, i, 0 };
            CHECK(sim_spawn("j", job_main, &j[i], lv[i], DSCHED_FIFO, 0) != NULL);
        }
        sim_finish(1000);
        CHECK_INT(s.n, 100);
        for (unsigned i = 1; i < s.n; i++) {
            int a = s.v[i - 1], b = s.v[i];
            CHECK(lv[a] > lv[b] || (lv[a] == lv[b] && a < b));
        }
    }
}

static void yielder(void *a)
{
    seq_t *s = a;
    seq_add(s, 1);
    dsched_yield();
    seq_add(s, 2);
}

static void test_yield_goes_behind_the_equals(void)
{
    seq_t s = { { 0 }, 0, { 0 } };
    job_t b = { &s, 10, 0 }, c = { &s, 11, 0 };
    sim_begin(3, NULL);
    sim_spawn("a", yielder, &s, 10, DSCHED_FIFO, 0);
    sim_spawn("b", job_main, &b, 10, DSCHED_FIFO, 0);
    sim_spawn("c", job_main, &c, 10, DSCHED_FIFO, 0);
    sim_finish(1000);
    static const int want[4] = { 1, 10, 11, 2 };
    CHECK_INT(s.n, 4);
    for (unsigned i = 0; i < s.n && i < 4; i++) {
        CHECK_INT(s.v[i], want[i]);
    }
}

typedef struct {
    dsched_waitq_t *wq;
    seq_t *s;
    int id;
    uint64_t deadline;
    uint8_t reason;
    uint64_t woke_at;
} blk_t;

static void blocker(void *a)
{
    blk_t *b = a;
    dsched_irq_t s = dsched_lock();
    dsched_task_t *t = dsched_g.core[dsched_this_core()].cur;
    dsched_block_locked(t, b->wq, DSCHED_WK_OBJ, b->deadline);
    dsched_unlock(s);
    s = dsched_lock();
    b->reason = t->wake;
    b->woke_at = sim_now();
    dsched_unlock(s);
    seq_add(b->s, b->id);
}

static void waker(void *a)
{
    dsched_waitq_t *wq = a;
    dsched_sleep_us(1000);
    for (;;) {
        dsched_irq_t s = dsched_lock();
        dsched_task_t *t = dsched_waitq_first(wq);
        if (t == NULL) {
            dsched_unlock(s);
            return;
        }
        CHECK(dsched_wake_locked(t, DSCHED_WAKE_EVENT, NULL));
        dsched_unlock(s);
    }
}

static void test_waiters_by_level_then_arrival_and_timeouts(void)
{
    static const uint8_t lv[5] = { 10, 20, 10, 15, 12 };
    /* run order: level 20 (1), 15 (3), 12 (4), 10 (0, 2): they block in that order; the list is by level */
    for (uint32_t seed = 1; seed <= SEEDS; seed++) {
        seq_t s = { { 0 }, 0, { 0 } };
        dsched_waitq_t wq;
        blk_t b[5];
        sim_begin(seed, NULL);
        dsched_waitq_init(&wq);
        for (int i = 0; i < 5; i++) {
            b[i] = (blk_t){ .wq = &wq, .s = &s, .id = i, .deadline = DSCHED_FOREVER };
        }
        b[4].deadline = 500;
        b[3].deadline = 40000;
        for (int i = 0; i < 5; i++) {
            CHECK(sim_spawn("b", blocker, &b[i], lv[i], DSCHED_FIFO, 0) != NULL);
        }
        sim_spawn("w", waker, &wq, 5, DSCHED_FIFO, 0);
        sim_finish(60000);
        static const int want[5] = { 4, 1, 3, 0, 2 };
        CHECK_INT(s.n, 5);
        for (unsigned i = 0; i < s.n && i < 5; i++) {
            CHECK_INT(s.v[i], want[i]);
        }
        CHECK_INT(b[4].reason, DSCHED_WAKE_TIMEOUT);
        CHECK_INT(b[4].woke_at, 500);
        CHECK_INT(b[1].reason, DSCHED_WAKE_EVENT);
        CHECK_INT(b[1].woke_at, 1000);
        CHECK(dsched_waitq_empty(&wq));
    }
}

static void test_a_core_that_does_not_exist_is_any_and_one_core_has_no_any(void)
{
    seq_t s = { { 0 }, 0, { 0 } };
    job_t j = { &s, 0, 0 };
    sim_begin(1, NULL);
    dsched_task_t *a = sim_spawn("any", job_main, &j, 10, DSCHED_FIFO, DSCHED_CORE_ANY);
    dsched_task_t *b = sim_spawn("far", job_main, &j, 10, DSCHED_FIFO, 7);
    dsched_task_t *c = sim_spawn("c0", job_main, &j, 10, DSCHED_FIFO, 0);
    CHECK(a != NULL && b != NULL && c != NULL);
    CHECK_INT(c->home, 0);
    CHECK_INT(c->allowed, 1);
    CHECK(!(c->flags & DSCHED_TF_ANY));
    CHECK(b->flags == a->flags && b->home == a->home);
#if NC > 1
    CHECK_INT(a->home, DSCHED_ROLE_CORE_APP);
    CHECK(a->flags & DSCHED_TF_ANY);
    CHECK_INT(a->allowed, (1 << NC) - 1);
#else
    CHECK_INT(a->home, 0);
    CHECK(!(a->flags & DSCHED_TF_ANY));
    CHECK_INT(a->allowed, 1);
#endif
    sim_finish(1000);
}

static void test_task_init_refuses_what_it_cannot_run(void)
{
    static uint8_t stack[SIM_STACK_BYTES] __attribute__((aligned(16)));
    static dsched_task_t t;
    dsched_task_cfg_t c;
    memset(&c, 0, sizeof c);
    sim_begin(1, NULL);
    c.name = "x";
    c.entry = job_main;
    c.stack = stack;
    c.stack_size = sizeof stack;
    c.level = 10;
    c.policy = DSCHED_FIFO;
    c.core = 0;
    dsched_task_cfg_t bad = c;
    bad.entry = NULL;
    CHECK_INT(dsched_task_init(&t, &bad), -DSCHED_EINVAL);
    bad = c;
    bad.stack_size = DSCHED_STACK_MIN - 1u;
    CHECK_INT(dsched_task_init(&t, &bad), -DSCHED_EINVAL);
    bad = c;
    bad.stack = stack + 1;
    CHECK_INT(dsched_task_init(&t, &bad), -DSCHED_EINVAL);
    bad = c;
    bad.policy = DSCHED_ORDINARY;
    CHECK_INT(dsched_task_init(&t, &bad), -DSCHED_EINVAL);
    bad = c;
    bad.level = DSCHED_LEVEL_ORDINARY;
    CHECK_INT(dsched_task_init(&t, &bad), -DSCHED_EINVAL);
}

#if NC > 1
static void test_two_cores_run_two_tasks_at_once(void)
{
    for (uint32_t seed = 1; seed <= SEEDS; seed++) {
        seq_t s = { { 0 }, 0, { 0 } };
        job_t a = { &s, 0, 5000 }, b = { &s, 1, 5000 };
        sim_begin(seed, NULL);
        sim_spawn("a", job_main, &a, 10, DSCHED_FIFO, 0);
        sim_spawn("b", job_main, &b, 10, DSCHED_FIFO, 1);
        sim_finish(20000);
        CHECK_INT(s.n, 2);
        CHECK_INT(s.at[0], 0);
        CHECK_INT(s.at[1], 0);
    }
}
#endif

static int overflow_calls;
static const char *overflow_name;

static bool on_overflow(dsched_task_t *t)
{
    overflow_calls++;
    overflow_name = t->name;
    return true;
}

static void smasher(void *a)
{
    (void)a;
    dsched_task_t *t = dsched_current();
    t->stack_base[0] = 0;
    dsched_sleep_us(10);
}

#if NC > 1
static dsched_sem_t g_far;
static unsigned long g_reads_at_give, g_reads_at_run;

static void far_waiter(void *arg)
{
    (void)arg;
    for (;;) {
        dsched_sem_take(&g_far, DSCHED_FOREVER);
        g_reads_at_run = sim_clock_reads();
    }
}

static void far_giver(void *arg)
{
    (void)arg;
    for (unsigned i = 0; i < 20u; i++) {
        dsched_sleep_us(1000);
        g_reads_at_run = 0;
        g_reads_at_give = sim_clock_reads();
        dsched_sem_give(&g_far, NULL);
        while (g_reads_at_run == 0u) {
            sim_work(5);
        }
        CHECK(g_reads_at_run - g_reads_at_give <= 1u);
    }
    dsched_task_suspend(dsched_current());
}

/* A wake across the cores, of a task without a budget: the clock is read once, by the switch, to charge the time of the
 * task that leaves. On the ESP32-S3 a read costs hundreds of cycles; there were six. */
static void test_a_wake_across_cores_reads_the_clock_once(void)
{
    sim_reset(&(sim_cfg_t){ .seed = 7 });
    dsched_sem_init(&g_far, 1, 0);
    CHECK(sim_spawn("waiter", far_waiter, NULL, 40, DSCHED_FIFO, 1) != NULL);
    CHECK(sim_spawn("giver", far_giver, NULL, 40, DSCHED_FIFO, 0) != NULL);
    sim_run_until(200000);
    CHECK(sim_violation() == NULL);
}
#endif

static void test_a_damaged_stack_is_reported_at_the_switch_out(void)
{
    static const dsched_hooks_t h = { .stack_overflow = on_overflow };
    overflow_calls = 0;
    sim_begin(1, &h);
    sim_spawn("smash", smasher, NULL, 10, DSCHED_FIFO, 0);
    sim_finish(1000);
    CHECK(overflow_calls >= 1);
    CHECK(overflow_name != NULL && strcmp(overflow_name, "smash") == 0);
}

int main(void)
{
    test_levels_run_highest_first();
    test_fifo_keeps_its_place_when_preempted();
    test_rr_rotates_at_the_end_of_its_slice();
    test_a_lone_rr_task_is_never_cut_short();
    test_a_hundred_tasks_at_mixed_levels();
    test_yield_goes_behind_the_equals();
    test_waiters_by_level_then_arrival_and_timeouts();
    test_a_core_that_does_not_exist_is_any_and_one_core_has_no_any();
    test_task_init_refuses_what_it_cannot_run();
#if NC > 1
    test_two_cores_run_two_tasks_at_once();
    test_a_wake_across_cores_reads_the_clock_once();
#endif
    test_a_damaged_stack_is_reported_at_the_switch_out();
    return t_report("test_dsched_core");
}
