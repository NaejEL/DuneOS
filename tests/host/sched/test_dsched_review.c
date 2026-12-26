/* Defects an independent review reproduced in dsched.c, dsched_timer.c and the port header (REVIEW-1). Each
 * case is the reproduction turned into an assertion; the comment names the rule it breaks. */
#include <stdio.h>

#include "sched_test.h"

#define LC (NC - 1)

#if DSCHED_SIM_CORES > 1
static dsched_task_t svc;
static uint8_t svc_stack[SIM_STACK_BYTES] __attribute__((aligned(16)));

static uint32_t rnd;
static unsigned bias_core;

/* Picks an action of one core 15 times out of 16, so that the other core is slow to take its interrupts. */
static int bias(unsigned n, const sim_action_t *a, void *u)
{
    (void)u;
    rnd = rnd * 1103515245u + 12345u;
    if (((rnd >> 16) & 0x7fffu) % 16u != 0u) {
        for (unsigned i = 0; i < n; i++) {
            if (a[i].core == bias_core) {
                return (int)i;
            }
        }
    }
    rnd = rnd * 1103515245u + 12345u;
    return (int)(((rnd >> 16) & 0x7fffu) % n);
}

static void biased_begin(uint32_t seed, const dsched_hooks_t *h, bool service, unsigned core)
{
    sim_cfg_t c;
    memset(&c, 0, sizeof c);
    c.seed = seed;
    c.hooks = h;
    c.chooser = bias;
    rnd = seed * 7919u;
    bias_core = core;
    sim_reset(&c);
    if (service) {
        dsched_service_start(&svc, svc_stack, sizeof svc_stack, "timer");
    }
}

#endif

static void spin(void *a)
{
    (void)a;
    for (;;) {
        sim_work(500);
    }
}

/* C6: equals share the core in slices, whatever preempts them. A preemptor that wakes every 5 ms must not
 * give a preempted task a new slice each time. */
static void periodic_preemptor(void *a)
{
    (void)a;
    for (;;) {
        dsched_sleep_us(5000);
        sim_work(50);
    }
}

static void test_equals_rotate_under_a_faster_preemptor(void)
{
    sim_begin(1, NULL);
    dsched_task_t *x = sim_spawn("x", spin, NULL, 5, DSCHED_RR, 0);
    dsched_task_t *y = sim_spawn("y", spin, NULL, 5, DSCHED_RR, 0);
    sim_spawn("h", periodic_preemptor, NULL, 20, DSCHED_FIFO, 0);
    sim_finish(10000000);
    uint64_t cx = dsched_task_consumed_us(x);
    uint64_t cy = dsched_task_consumed_us(y);
    CHECK(cx > 3000000u);
    CHECK(cy > 3000000u);
    CHECK(cx < 2u * cy && cy < 2u * cx);
}

static void test_a_preempted_task_keeps_the_rest_of_its_slice(void)
{
    sim_begin(1, NULL);
    dsched_task_t *x = sim_spawn("x", spin, NULL, 5, DSCHED_RR, 0);
    dsched_task_t *y = sim_spawn("y", spin, NULL, 5, DSCHED_RR, 0);
    sim_spawn("h", periodic_preemptor, NULL, 20, DSCHED_FIFO, 0);
    sim_finish(1000000);
    CHECK(dsched_task_consumed_us(x) > 0u);
    CHECK(dsched_task_consumed_us(y) > 0u);
}

#if DSCHED_SIM_CORES > 1
/* Delete of a task that is ending itself: the task is handed back once, and delete says it already ended. */
static dsched_task_t *victim;
static int del_ret;
static int dead_calls;

static void victim_body(void *a)
{
    (void)a;
    sim_work(100);
}

static bool victim_zombie_linked(void)
{
    for (dsched_node_t *n = dsched_g.zombies.next; n != &dsched_g.zombies; n = n->next) {
        if (n == &victim->link) {
            return true;
        }
    }
    return false;
}

static void killer(void *a)
{
    (void)a;
    dsched_sleep_until_us(100);
    del_ret = dsched_task_delete(victim);
    dsched_irq_t s = dsched_lock();
    bool linked = victim_zombie_linked();
    bool freed = victim->state == DSCHED_ST_FREE;
    dsched_unlock(s);
    CHECK(!(del_ret == 0 && linked));
    CHECK(!(linked && freed));
    if (linked) {
        dsched_reap_one();
    }
}

static void count_dead(dsched_task_t *t)
{
    if (t == victim) {
        dead_calls++;
    }
}

static void test_delete_of_a_task_that_ends_itself_hands_it_back_once(void)
{
    static const dsched_hooks_t h = { .task_dead = count_dead };
    for (uint32_t seed = 1; seed <= 600; seed++) {
        biased_begin(seed, &h, false, 0);
        dead_calls = 0;
        del_ret = 99;
        victim = sim_spawn("victim", victim_body, NULL, 10, DSCHED_FIFO, LC);
        sim_spawn("killer", killer, NULL, 20, DSCHED_FIFO, 0);
        sim_finish(3000);
        CHECK(dead_calls <= 1);
    }
}

/* AC14, I6: an "any" task preempted at its home core goes to an idle core at once. */
static uint64_t any_done;

static void any_job(void *a)
{
    (void)a;
    sim_work(1000);
    any_done = sim_now();
}

static void hog(void *a)
{
    (void)a;
    dsched_sleep_until_us(500);
    sim_work(5000000);
}

static void first_job(void *a)
{
    (void)a;
    sim_work(200);
}

static void test_an_any_task_preempted_at_home_runs_on_an_idle_core(void)
{
    sim_begin(1, NULL);
    any_done = 0;
    for (int c = 0; c < LC; c++) {
        sim_spawn("first", first_job, NULL, 10, DSCHED_FIFO, c);
    }
    sim_spawn("any", any_job, NULL, 5, DSCHED_FIFO, DSCHED_CORE_ANY);
    sim_spawn("hog", hog, NULL, 20, DSCHED_FIFO, LC);
    sim_finish(8000000);
    CHECK(any_done != 0u);
    CHECK(any_done < 3000u);
}

/* The window of a demoted hard task ends on time, whichever core woke it. */
static uint64_t hard_ran_at;
static dsched_sem_t hard_sem;

static void hard_body(void *a)
{
    (void)a;
    sim_work(2500);
    dsched_sem_take(&hard_sem, DSCHED_FOREVER);
    sim_work(10);
    hard_ran_at = sim_now();
}

static void level5_service(void *a)
{
    (void)a;
    dsched_sleep_until_us(3000);
    sim_work(2000000);
}

static void give_hard(void *a)
{
    (void)a;
    dsched_sem_give(&hard_sem, NULL);
}

static void window_case(unsigned giver)
{
    sim_begin(1, NULL);
    dsched_sem_init(&hard_sem, 1, 0);
    hard_ran_at = 0;
    dsched_task_cfg_t c;
    memset(&c, 0, sizeof c);
    c.name = "hard";
    c.entry = hard_body;
    c.level = 80;
    c.policy = DSCHED_FIFO;
    c.core = LC;
    c.budget_us = 2000;
    c.period_us = 10000;
    sim_spawn_cfg(&c);
    sim_spawn("svc", level5_service, NULL, 5, DSCHED_FIFO, LC);
    sim_at(4000, giver, give_hard, NULL);
    sim_finish(3000000);
    CHECK(hard_ran_at != 0u);
    CHECK(hard_ran_at < 12000u);
}

static void test_a_demoted_task_woken_from_another_core_gets_its_window_end(void)
{
    window_case(LC);
    window_case(0);
}

/* C14: the overflow hook gets a task that is still current on this core, never one that was handed back. */
static int hook_calls;
static int hook_bad;
static dsched_task_t *ovf;
static bool ovf_dead;

static bool on_overflow(dsched_task_t *t)
{
    hook_calls++;
    if (t == ovf) {
        unsigned c = dsched_port_core_id();
        if (ovf_dead || t->on_core != c + 1u || dsched_g.core[c].cur != t) {
            hook_bad++;
        }
    }
    return true;
}

static void ovf_dead_hook(dsched_task_t *t)
{
    if (t == ovf) {
        ovf_dead = true;
    }
}

static void ovf_body(void *a)
{
    (void)a;
    sim_work(50);
    memset(dsched_current()->stack_base, 0, 4);
}

static void test_the_overflow_hook_runs_while_the_task_is_held_by_its_core(void)
{
    static const dsched_hooks_t h = { .task_dead = ovf_dead_hook, .stack_overflow = on_overflow };
    hook_calls = hook_bad = 0;
    for (uint32_t seed = 1; seed <= 600; seed++) {
        biased_begin(seed, &h, true, LC);
        ovf_dead = false;
        ovf = sim_spawn("ovf", ovf_body, NULL, 10, DSCHED_FIFO, 0);
        sim_spawn("low", spin, NULL, 5, DSCHED_FIFO, 0);
        sim_finish(2000);
    }
    CHECK(hook_calls >= 600);
    CHECK_INT(hook_bad, 0);
}
#endif

int main(void)
{
    test_equals_rotate_under_a_faster_preemptor();
    test_a_preempted_task_keeps_the_rest_of_its_slice();
#if DSCHED_SIM_CORES > 1
    test_delete_of_a_task_that_ends_itself_hands_it_back_once();
    test_an_any_task_preempted_at_home_runs_on_an_idle_core();
    test_a_demoted_task_woken_from_another_core_gets_its_window_end();
    test_the_overflow_hook_runs_while_the_task_is_held_by_its_core();
#endif
    return t_report("test_dsched_review");
}
