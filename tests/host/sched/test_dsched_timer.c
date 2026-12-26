/* AC3 (SPEC-SCHED-01): timeouts end exactly, in deadline order, and a core with nothing to time takes no interrupt. */
#include "sched_test.h"

#define TASKS 100u
#define ROUNDS 10u

static uint64_t g_target[TASKS * ROUNDS];
static uint64_t g_actual[TASKS * ROUNDS];
static unsigned g_n;

static void random_sleeper(void *a)
{
    uint32_t x = (uint32_t)(uintptr_t)a * 2654435761u + 12345u;
    for (unsigned i = 0; i < ROUNDS; i++) {
        x = x * 1664525u + 1013904223u;
        uint64_t target = sim_now() + 1u + (x >> 12) % 5000u;
        dsched_sleep_until_us(target);
        if (g_n < TASKS * ROUNDS) {
            g_target[g_n] = target;
            g_actual[g_n] = sim_now();
            g_n++;
        }
    }
}

static void run_random(int core, uint32_t seed)
{
    g_n = 0;
    sim_begin(seed, NULL);
    for (uintptr_t i = 1; i <= TASKS; i++) {
        CHECK(sim_spawn("s", random_sleeper, (void *)i, (uint8_t)(10 + i % 5), DSCHED_FIFO, core) != NULL);
    }
    sim_finish(200000);
    CHECK_INT(g_n, TASKS * ROUNDS);
    for (unsigned i = 0; i < g_n; i++) {
        CHECK(g_actual[i] == g_target[i]);
        if (i > 0) {
            CHECK(g_target[i] >= g_target[i - 1]);
        }
    }
}

static void test_a_thousand_timeouts_end_in_deadline_order_at_the_exact_time(void)
{
    for (uint32_t seed = 1; seed <= 6; seed++) {
        run_random(DSCHED_CORE_ANY, seed);
        run_random(0, seed);
    }
}

static void computer(void *a)
{
    sim_work((uint64_t)(uintptr_t)a);
}

static void test_a_lone_task_computing_takes_no_timer_interrupt(void)
{
    static const struct { uint8_t level; dsched_policy_t pol; } k[3] = {
        { DSCHED_LEVEL_ORDINARY, DSCHED_ORDINARY }, { 10, DSCHED_FIFO }, { 10, DSCHED_RR } };
    for (int i = 0; i < 3; i++) {
        sim_begin(1, NULL);
        CHECK(sim_spawn("lone", computer, (void *)(uintptr_t)10000000u, k[i].level, k[i].pol, 0) != NULL);
        sim_finish(10000001);
        CHECK_INT(dsched_stats().timer_irqs, 0);
        for (unsigned c = 0; c < NC; c++) {
            CHECK_INT(sim_timer_irqs(c), 0);
        }
        CHECK_INT(sim_now(), 10000001);
    }
}

static void ten_ms_loop(void *a)
{
    (void)a;
    for (;;) {
        dsched_sleep_us(10000);
    }
}

static void test_a_ten_ms_sleeper_causes_a_hundred_interrupts_a_second_on_its_core_only(void)
{
    for (uint32_t seed = 1; seed <= 4; seed++) {
        sim_begin(seed, NULL);
        sim_spawn("loop", ten_ms_loop, NULL, 10, DSCHED_FIFO, 0);
        sim_finish(1000001);
        CHECK_INT(sim_timer_irqs(0), 100);
        for (unsigned c = 1; c < NC; c++) {
            CHECK_INT(sim_timer_irqs(c), 0);
        }
    }
}

typedef struct { seq_t *s; int id; uint64_t at; } nap_t;

static void napper(void *a)
{
    nap_t *n = a;
    dsched_sleep_us(n->at);
    seq_add(n->s, n->id);
}

static void busy(void *a)
{
    dsched_sleep_us(500);
    sim_work((uint64_t)(uintptr_t)a);
}

static void test_a_wake_waits_for_a_busier_task_and_preempts_a_lower_one(void)
{
    for (uint32_t seed = 1; seed <= SEEDS; seed++) {
        seq_t s = { { 0 }, 0, { 0 } };
        nap_t lo = { &s, 1, 1000 }, hi = { &s, 2, 1000 };
        sim_begin(seed, NULL);
        sim_spawn("busy", busy, (void *)(uintptr_t)3000u, 20, DSCHED_FIFO, 0);
        sim_spawn("lo", napper, &lo, 10, DSCHED_FIFO, 0);
        sim_spawn("hi", napper, &hi, 30, DSCHED_FIFO, 0);
        sim_finish(10000);
        CHECK_INT(s.n, 2);
        CHECK_INT(s.v[0], 2);
        CHECK_INT(s.at[0], 1000);
        CHECK_INT(s.v[1], 1);
        CHECK_INT(s.at[1], 3500);
    }
}

static void test_a_sleep_to_a_past_deadline_returns_at_once(void)
{
    seq_t s = { { 0 }, 0, { 0 } };
    nap_t n = { &s, 1, 0 };
    sim_begin(1, NULL);
    sim_spawn("n", napper, &n, 10, DSCHED_FIFO, 0);
    sim_finish(1000);
    CHECK_INT(s.n, 1);
    CHECK_INT(s.at[0], 0);
    CHECK_INT(sim_timer_irqs(0), 0);
}

int main(void)
{
    test_a_thousand_timeouts_end_in_deadline_order_at_the_exact_time();
    test_a_lone_task_computing_takes_no_timer_interrupt();
    test_a_ten_ms_sleeper_causes_a_hundred_interrupts_a_second_on_its_core_only();
    test_a_wake_waits_for_a_busier_task_and_preempts_a_lower_one();
    test_a_sleep_to_a_past_deadline_returns_at_once();
    return t_report("test_dsched_timer");
}
