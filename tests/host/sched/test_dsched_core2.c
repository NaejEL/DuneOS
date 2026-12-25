/* The faults an independent review (REVIEW-2) found in the fixes of the first one, and the faults of the same kind
 * around them. Each case is a reproduction turned into an assertion, and fails on the code it was found in.
 * What they have in common: a task's life (stopped, handed a result, deleted, ending itself, resumed), its level
 * and its place (queue, wait list, core) are changed by several functions, and each one assumed what the others
 * leave. The rules are written in dsched_internal.h ("The task state machine"). */
#include <stdio.h>
#include <stdlib.h>
#include <sys/wait.h>
#include <unistd.h>

#include "sched_test.h"

#define LC (NC - 1)

static void spin(void *a)
{
    (void)a;
    for (;;) {
        sim_work(500);
    }
}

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

static uint32_t kernel_cost;

static void biased_begin(uint32_t seed, const dsched_hooks_t *h, bool service, unsigned core)
{
    sim_cfg_t c;
    memset(&c, 0, sizeof c);
    c.seed = seed;
    c.hooks = h;
    c.chooser = bias;
    c.kernel_cost_us = kernel_cost;
    rnd = seed * 7919u;
    bias_core = core;
    sim_reset(&c);
    if (service) {
        dsched_service_start(&svc, svc_stack, sizeof svc_stack, "timer");
    }
}
#endif

/* --- A stopped task is in no queue ----------------------------------------------------------------- */

#if DSCHED_SIM_CORES > 1
/* A mutex is handed to t (level 5, kept off its core by a level-15 hog); a level-10 task on the other core then
 * waits for it, and t inherits 10. t is stopped before it ran: the mutex goes back, and t's level falls while
 * it is SUSPENDED or being deleted, in no queue. Changing the level of a task that was still marked READY put it
 * back in the ready queue: a suspended or deleted task ran. */
static dsched_mutex_t pm;
static dsched_task_t *pt;
static bool p_frozen;
static int p_ran_frozen, p_hgot, p_delete;

static void p_t(void *a)
{
    (void)a;
    dsched_mutex_lock(&pm, DSCHED_FOREVER);
    if (p_frozen) {
        p_ran_frozen++;
    }
    dsched_mutex_unlock(&pm);
}

static void p_h(void *a)
{
    (void)a;
    dsched_sleep_until_us(200);
    dsched_mutex_lock(&pm, DSCHED_FOREVER);
    p_hgot++;
    dsched_mutex_unlock(&pm);
}

static void p_ctl(void *a)
{
    (void)a;
    dsched_mutex_lock(&pm, DSCHED_FOREVER);
    dsched_sleep_until_us(100);
    dsched_mutex_unlock(&pm);
}

static void p_hog(void *a)
{
    (void)a;
    dsched_sleep_until_us(50);
    sim_work(1000);
}

static void p_kill(void *a)
{
    (void)a;
    dsched_sleep_until_us(300);
    p_frozen = true;
    if (p_delete) {
        dsched_task_delete(pt);
        sim_poison(pt);
    } else {
        dsched_task_suspend(pt);
    }
}

static void test_a_handed_waiter_that_is_stopped_stays_out_of_the_queue(void)
{
    for (p_delete = 0; p_delete < 2; p_delete++) {
        for (uint32_t s = 1; s <= 50; s++) {
            sim_begin(s, NULL);
            dsched_mutex_init(&pm, false);
            p_frozen = false;
            p_ran_frozen = p_hgot = 0;
            sim_spawn("ctl", p_ctl, NULL, 30, DSCHED_FIFO, 0);
            pt = sim_spawn("t", p_t, NULL, 5, DSCHED_FIFO, 0);
            sim_spawn("hog", p_hog, NULL, 15, DSCHED_FIFO, 0);
            sim_spawn("h", p_h, NULL, 10, DSCHED_FIFO, LC);
            sim_spawn("kill", p_kill, NULL, 40, DSCHED_FIFO, 0);
            sim_run_until(4000);
            CHECK(sim_violation() == NULL);
            CHECK_INT(p_ran_frozen, 0);
            CHECK_INT(p_hgot, 1);
            if (!p_delete) {
                CHECK(pt->state == DSCHED_ST_SUSPENDED);
                CHECK(!dsched_node_linked(&pt->link));
            }
        }
    }
}
#endif

/* --- A mutex given back with nobody waiting is free ------------------------------------------------ */

static dsched_mutex_t qm;
static dsched_task_t *qt;
static int q_r;

static void q_t(void *a)
{
    (void)a;
    dsched_mutex_lock(&qm, DSCHED_FOREVER);
}

static void q_kill(void *a)
{
    (void)a;
    dsched_mutex_lock(&qm, DSCHED_FOREVER);
    dsched_sleep_until_us(100);
    dsched_mutex_unlock(&qm);
    dsched_task_delete(qt);
    sim_poison(qt);
    q_r = dsched_mutex_lock(&qm, 1000);
}

static void test_a_mutex_handed_to_a_deleted_waiter_is_free_again(void)
{
    sim_begin(1, NULL);
    dsched_mutex_init(&qm, false);
    q_r = 99;
    sim_spawn("k", q_kill, NULL, 30, DSCHED_FIFO, 0);
    qt = sim_spawn("t", q_t, NULL, 5, DSCHED_FIFO, 0);
    sim_finish(5000);
    CHECK_INT(q_r, 0);
}

static dsched_task_t *qs_t;
static dsched_sem_t qs;
static int qs_r;

static void qs_wait(void *a)
{
    (void)a;
    dsched_sem_take(&qs, DSCHED_FOREVER);
    spin(NULL);
}

static void qs_kill(void *a)
{
    (void)a;
    dsched_sleep_us(100);
    dsched_sem_give(&qs, NULL);
    dsched_task_suspend(qs_t);
    qs_r = dsched_sem_take(&qs, 1000);
}

static void test_a_token_handed_to_a_suspended_waiter_is_back_in_the_count(void)
{
    sim_begin(1, NULL);
    dsched_sem_init(&qs, 1, 0);
    qs_r = 99;
    qs_t = sim_spawn("w", qs_wait, NULL, 5, DSCHED_FIFO, 0);
    sim_spawn("ctl", qs_kill, NULL, 10, DSCHED_FIFO, 0);
    sim_finish(100000);
    CHECK_INT(qs_r, 0);
}

/* --- Delete against a task that ends itself: the deleter reads nothing that was given back --------- */

#if DSCHED_SIM_CORES > 1
static dsched_task_t *cv;
static int c_ret, c_dead, c_begun;

/* The core's test hook, called when delete has read the state of its victim and found it neither free nor a
 * zombie. A victim that was reaped before the call reads as 0xDD: that schedule called delete on a dead handle,
 * which no rule covers, and it ends here (exit 5) before delete touches anything else. */
void dsched_check_delete_begun(const dsched_task_t *t)
{
    if (t->state > DSCHED_ST_ZOMBIE) {
        _exit(5);
    }
    c_begun = 1;
}

static void c_body(void *a)
{
    (void)a;
    sim_work(100);
}

static void c_kill(void *a)
{
    (void)a;
    dsched_sleep_until_us(100);
    c_ret = dsched_task_delete(cv);
}

static void c_dead_hook(dsched_task_t *t)
{
    if (t == cv) {
        c_dead++;
    }
}

/* One schedule, run in a child process: the fault was a write to storage already handed back, which killed it. */
static int c_schedule(uint32_t s)
{
    static const dsched_hooks_t h = { .task_dead = c_dead_hook };
    fflush(stdout);
    fflush(stderr);
    pid_t pid = fork();
    if (pid == 0) {
        biased_begin(s, &h, true, (s & 1u) != 0u ? 0u : (unsigned)LC);
        c_ret = 99;
        c_dead = 0;
        c_begun = 0;
        cv = sim_spawn("victim", c_body, NULL, 10, DSCHED_FIFO, LC);
        sim_spawn("killer", c_kill, NULL, 20, DSCHED_FIFO, 0);
        sim_run_until(3000);
        /* Whoever ended it, the storage was handed back once: by the deleter (0, no hook call) or by the reaper. */
        bool once = (c_ret == 0 && c_dead == 0) || (c_ret == -DSCHED_EINVAL && c_dead == 1);
        _exit(sim_violation() != NULL ? 3 : (!c_begun ? 5 : (once ? 0 : 4)));
    }
    int w = 0;
    waitpid(pid, &w, 0);
    return WIFSIGNALED(w) ? 100 : WEXITSTATUS(w);
}

static void test_delete_of_a_task_that_ends_itself_is_held_off_the_reaper(void)
{
    int crash = 0, viol = 0, twice = 0, valid = 0;
    for (uint32_t s = 1; s <= 600; s++) {
        kernel_cost = 1u + s % 3u;   /* time spent under the lock, so that the victim ends while the deleter relocks */
        int r = c_schedule(s);
        crash += r == 100;
        viol += r == 3;
        twice += r == 4;
        valid += r != 5;
    }
    kernel_cost = 0;
    CHECK_INT(crash, 0);
    CHECK_INT(viol, 0);
    CHECK_INT(twice, 0);
    CHECK(valid > 200);
}

/* A resume cannot undo a claim, and the claimed task is not listed for the reaper. */
static dsched_task_t *dv;
static int d_ret, d_resumed_ran;

static void d_body(void *a)
{
    (void)a;
    for (;;) {
        sim_work(50);
        if (d_ret == 0) {
            d_resumed_ran++;
        }
    }
}

static void d_ctl(void *a)
{
    (void)a;
    dsched_sleep_until_us(200);
    d_ret = dsched_task_delete(dv);
    sim_poison(dv);
}

static void d_resume(void *a)
{
    (void)a;
    dsched_task_resume(dv);
}

static void test_a_resume_after_a_delete_does_nothing(void)
{
    for (uint32_t s = 1; s <= 30; s++) {
        biased_begin(s, NULL, true, LC);
        d_ret = 99;
        d_resumed_ran = 0;
        dv = sim_spawn("v", d_body, NULL, 5, DSCHED_FIFO, LC);
        sim_spawn("c", d_ctl, NULL, 20, DSCHED_FIFO, 0);
        for (unsigned i = 0; i < 6; i++) {
            sim_at(190u + 4u * i, 0, d_resume, NULL);
        }
        sim_run_until(5000);
        CHECK(sim_violation() == NULL);
        CHECK_INT(d_ret, 0);
        CHECK_INT(d_resumed_ran, 0);
    }
}
#endif

/* --- An "any" task is offered to an idle core as often as it needs to be -------------------------- */

#if DSCHED_SIM_CORES > 1
/* An interrupt on the home core wakes an "any" task, then a pinned higher one: the first was the head and the home
 * core was about to take it, then the second went ahead of it, and nobody offered it to the sleeping core. */
static dsched_sem_t xs, ys;
static uint64_t x_at;

static void d3x(void *a)
{
    (void)a;
    dsched_sem_take(&xs, DSCHED_FOREVER);
    x_at = sim_now();
}

static void d3y(void *a)
{
    (void)a;
    dsched_sem_take(&ys, DSCHED_FOREVER);
    sim_work(3000000);
}

static void d3i(void *a)
{
    (void)a;
    dsched_sem_give(&xs, NULL);
    dsched_sem_give(&ys, NULL);
}

static void test_an_any_task_overtaken_in_its_home_queue_is_offered_again(void)
{
    for (uint32_t s = 1; s <= 100; s++) {
        sim_begin(s, NULL);
        dsched_sem_init(&xs, 1, 0);
        dsched_sem_init(&ys, 1, 0);
        x_at = 0;
        sim_spawn("x", d3x, NULL, 5, DSCHED_FIFO, DSCHED_CORE_ANY);
        sim_spawn("y", d3y, NULL, 20, DSCHED_FIFO, LC);
        sim_at(2000, LC, d3i, NULL);
        sim_run_until(1000000);
        CHECK(sim_violation() == NULL);
        CHECK(x_at != 0u);
    }
}

/* The current task's level rises (a higher waiter on a mutex it holds) while the "any" task it was about to give
 * way to waits in its queue: the pending switch is gone and the idle core must be told. */
static dsched_mutex_t om;
static dsched_sem_t os;
static uint64_t o_at;

static void o_holder(void *a)
{
    (void)a;
    dsched_mutex_lock(&om, DSCHED_FOREVER);
    sim_work(3000000);
    dsched_mutex_unlock(&om);
}

static void o_any(void *a)
{
    (void)a;
    dsched_sem_take(&os, DSCHED_FOREVER);
    o_at = sim_now();
}

static void o_irq(void *a)
{
    (void)a;
    dsched_sem_give(&os, NULL);
}

static void o_waiter(void *a)
{
    (void)a;
    dsched_sleep_until_us(2000);
    dsched_mutex_lock(&om, 1000);
}

static void test_an_any_task_is_offered_again_when_the_current_task_is_raised(void)
{
    for (uint32_t s = 1; s <= 100; s++) {
        sim_begin(s, NULL);
        dsched_mutex_init(&om, false);
        dsched_sem_init(&os, 1, 0);
        o_at = 0;
        sim_spawn("holder", o_holder, NULL, 3, DSCHED_FIFO, LC);
        sim_spawn("any", o_any, NULL, 5, DSCHED_FIFO, DSCHED_CORE_ANY);
        sim_spawn("waiter", o_waiter, NULL, 10, DSCHED_FIFO, 0);
        sim_at(2000, LC, o_irq, NULL);
        sim_run_until(1000000);
        CHECK(sim_violation() == NULL);
        CHECK(o_at != 0u);
    }
}
#endif

/* --- A task that comes back is brought level with the others of its class -------------------------- */

static dsched_task_t *ra, *rb;

static void rs_ctl(void *a)
{
    (void)a;
    dsched_sleep_until_us(1000);
    dsched_task_suspend(ra);
    dsched_sleep_until_us(10000000);
    dsched_task_resume(ra);
}

static void test_a_resumed_ordinary_task_does_not_leave_its_peer_without_the_core(void)
{
    sim_begin(1, NULL);
    ra = sim_spawn("a", spin, NULL, 1, DSCHED_ORDINARY, 0);
    rb = sim_spawn("b", spin, NULL, 1, DSCHED_ORDINARY, 0);
    sim_spawn("c", rs_ctl, NULL, 30, DSCHED_FIFO, 0);
    sim_run_until(10000001);
    uint64_t b0 = dsched_task_consumed_us(rb);
    sim_finish(15000000);
    CHECK(dsched_task_consumed_us(rb) - b0 > 1500000u);
    CHECK(dsched_task_consumed_us(ra) > 1500000u);
}

#if DSCHED_SIM_CORES > 1
/* An "any" ordinary task that ran 10 s on a core where its peers do not compete goes home with a debt of 10 s:
 * it is clamped, so it shares its home core at once. */
static void svc_work(void *a)
{
    (void)a;
    dsched_sleep_until_us(100);
    sim_work(10000000);
}

static void own0(void *a)
{
    (void)a;
    dsched_sleep_until_us(10000100);
    spin(NULL);
}

static void test_an_any_ordinary_task_back_home_is_not_held_off_by_its_history(void)
{
    sim_begin(1, NULL);
    dsched_task_cfg_t c;
    memset(&c, 0, sizeof c);
    c.name = "any";
    c.entry = spin;
    c.level = 1;
    c.policy = DSCHED_ORDINARY;
    c.core = DSCHED_CORE_ANY;
    dsched_task_t *a = sim_spawn_cfg(&c);
    c.name = "p";
    c.core = 1;
    sim_spawn_cfg(&c);
    sim_spawn("svc", svc_work, NULL, 5, DSCHED_FIFO, 1);
    sim_spawn("own0", own0, NULL, 5, DSCHED_FIFO, 0);
    sim_run_until(10000200);
    uint64_t b = dsched_task_consumed_us(a);
    sim_finish(14000000);
    CHECK(dsched_task_consumed_us(a) - b > 1000000u);
}

/* An equal woken from the other core beside a computing RR task gets its slice started by a directed interrupt. */
static dsched_sem_t xs2;
static dsched_task_t *yv;

static void yb(void *a)
{
    (void)a;
    dsched_sem_take(&xs2, DSCHED_FOREVER);
    spin(NULL);
}

static void g_give(void *a)
{
    (void)a;
    dsched_sleep_until_us(50000);
    dsched_sem_give(&xs2, NULL);
}

static void test_an_equal_woken_from_another_core_gets_its_share(void)
{
    sim_begin(1, NULL);
    dsched_sem_init(&xs2, 1, 0);
    sim_spawn("x", spin, NULL, 5, DSCHED_RR, 1);
    yv = sim_spawn("y", yb, NULL, 5, DSCHED_RR, 1);
    sim_spawn("g", g_give, NULL, 10, DSCHED_FIFO, 0);
    sim_finish(5000000);
    CHECK(dsched_task_consumed_us(yv) > 1500000u);
}
#endif

/* --- A slice is not given back by a preemptor ----------------------------------------------------- */

static void fast_preemptor(void *a)
{
    (void)a;
    uint64_t n = 0;
    for (;;) {
        n += 50;
        dsched_sleep_until_us(n);
        sim_work(5);
    }
}

static void test_equals_rotate_under_a_preemptor_faster_than_a_unit(void)
{
    sim_begin(1, NULL);
    dsched_task_t *x = sim_spawn("x", spin, NULL, 5, DSCHED_RR, 0);
    dsched_task_t *y = sim_spawn("y", spin, NULL, 5, DSCHED_RR, 0);
    sim_spawn("h", fast_preemptor, NULL, 20, DSCHED_FIFO, 0);
    sim_finish(2000000);
    CHECK(dsched_task_consumed_us(x) > 400000u);
    CHECK(dsched_task_consumed_us(y) > 400000u);
}

int main(void)
{
#if DSCHED_SIM_CORES > 1
    test_a_handed_waiter_that_is_stopped_stays_out_of_the_queue();
#endif
    test_a_mutex_handed_to_a_deleted_waiter_is_free_again();
    test_a_token_handed_to_a_suspended_waiter_is_back_in_the_count();
#if DSCHED_SIM_CORES > 1
    test_delete_of_a_task_that_ends_itself_is_held_off_the_reaper();
    test_a_resume_after_a_delete_does_nothing();
    test_an_any_task_overtaken_in_its_home_queue_is_offered_again();
    test_an_any_task_is_offered_again_when_the_current_task_is_raised();
#endif
    test_a_resumed_ordinary_task_does_not_leave_its_peer_without_the_core();
#if DSCHED_SIM_CORES > 1
    test_an_any_ordinary_task_back_home_is_not_held_off_by_its_history();
    test_an_equal_woken_from_another_core_gets_its_share();
#endif
    test_equals_rotate_under_a_preemptor_faster_than_a_unit();
    return t_report("test_dsched_core2");
}
