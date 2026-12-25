/* The faults of the third independent review (REVIEW-3) and the faults of the same kind around them. Each case is
 * a reproduction turned into an assertion. What they have in common: the task that stops, deletes or resumes is on
 * ANOTHER core than its victim and the kernel costs time (sim_cfg_t.kernel_cost_us), so the victim's core takes its
 * interrupt late: the windows of dsched_internal.h "After a relock" are then open for as long as the schedule
 * keeps them open. */
#include <stdio.h>
#include <stdlib.h>

#include "class_test.h"

static uint64_t used_n[4];
static dsched_sem_t b_sem;
static int b_took, b_r1, b_r2;
static dsched_task_t *b_waiter;

static void b_take(void *a)
{
    (void)a;
    for (;;) {
        if (dsched_sem_take(&b_sem, DSCHED_FOREVER) == 0) {
            b_took++;
        }
    }
}

static void b_give(void *a)
{
    (void)a;
    dsched_sleep_us(100);
    b_r1 = dsched_sem_give(&b_sem, NULL);
    b_r2 = dsched_sem_give(&b_sem, NULL);
    dsched_task_suspend(b_waiter);
    dsched_task_resume(b_waiter);
    dsched_sleep_us(100000);
}

/* Two gives on a binary semaphore both said 0 while its waiter was handed the first: if the waiter is stopped
 * before it ran, the token is given back, and the second give's token is still there. Both are taken. */
static void test_a_token_that_a_give_reported_is_never_lost(void)
{
    sim_begin(1, NULL);
    dsched_sem_init(&b_sem, 1, 0);
    b_took = 0;
    b_waiter = sim_spawn("w", b_take, NULL, 5, DSCHED_FIFO, 0);
    sim_spawn("g", b_give, NULL, 9, DSCHED_FIFO, 0);
    sim_run_until(50000);
    CHECK(sim_violation() == NULL);
    CHECK_INT(b_r1, 0);
    CHECK_INT(b_r2, 0);
    CHECK_INT(b_took, 2);
}

static void ngrind(void *a)
{
    for (;;) {
        sim_work(100);
        used_n[(uintptr_t)a] += 100;
    }
}

static void nfast(void *a)
{
    uint64_t p = (uintptr_t)a;
    uint64_t t = 0;
    for (;;) {
        t += p;
        dsched_sleep_until_us(t);
        sim_work(1);
    }
}

/* A task of nice -20 that a preemptor interrupts every 80 us ran for less than one unit of its weight each
 * time: its virtual time never grew and its nice 0 peer got nothing. */
static void test_a_peer_of_a_nice_minus_twenty_task_runs_under_a_fast_preemptor(void)
{
    sim_begin(1, NULL);
    memset(used_n, 0, sizeof used_n);
    dsched_task_cfg_t c = cfg_of("n", ngrind, (void *)1, DSCHED_LEVEL_ORDINARY, DSCHED_ORDINARY, 0);
    c.nice = -20;
    sim_spawn_cfg(&c);
    c = cfg_of("z", ngrind, (void *)2, DSCHED_LEVEL_ORDINARY, DSCHED_ORDINARY, 0);
    sim_spawn_cfg(&c);
    sim_spawn("fast", nfast, (void *)80, 30, DSCHED_FIFO, 0);
    sim_run_until(400000);
    CHECK(sim_violation() == NULL);
    CHECK(used_n[2] > 1000u);
}

#if DSCHED_SIM_CORES > 1

static uint32_t rs;

static int pick(unsigned n, const sim_action_t *a, void *u)
{
    (void)a;
    (void)u;
    rs = rs * 1103515245u + 12345u;
    return n == 1u ? 0 : (int)(((rs >> 16) & 0x7fffu) % n);
}

static void begin_random(uint32_t seed, uint32_t cost, const dsched_hooks_t *h)
{
    sim_cfg_t k;
    memset(&k, 0, sizeof k);
    k.chooser = pick;
    k.kernel_cost_us = cost;
    k.hooks = h;
    rs = seed * 7919u;
    sim_reset(&k);
}

/* --- A claimed task takes nothing ------------------------------------------------------------------------ */

/* A waiter on core 1 is handed a mutex, a token or an item; core 0 deletes it before it ran. The result goes back
 * to the object, and the victim, whose core has not yet taken its interrupt, must not take it again as a zombie:
 * the mutex stayed locked for good, tokens and items vanished. */
static dsched_task_t *v_task;
static dsched_mutex_t v_m;
static dsched_sem_t v_s;
static dsched_queue_t v_q;
static uint32_t v_qb[2];
static int v_obj, v_got, v_del, v_pend, v_gap;

static dsched_evgrp_t bc_group;
static dsched_task_t *bc_victim;
static uint32_t bc_at_claim;

void dsched_check_delete_begun(const dsched_task_t *t)
{
    if (t == v_task) {
        v_pend = (t->wait_kind & DSCHED_WK_HANDED) != 0;
    }
    if (t == bc_victim) {
        bc_at_claim = bc_group.bits;
    }
}

static void v_victim(void *a)
{
    (void)a;
    uint32_t item;
    int r;
    if (v_obj == 0) {
        r = dsched_mutex_lock(&v_m, DSCHED_FOREVER);
        if (r == 0) {
            v_got = 1;
            dsched_mutex_unlock(&v_m);
        }
    } else if (v_obj == 1) {
        r = dsched_sem_take(&v_s, DSCHED_FOREVER);
        v_got = r == 0;
    } else {
        r = dsched_queue_receive(&v_q, &item, DSCHED_FOREVER);
        v_got = r == 0;
    }
    for (;;) {
        dsched_sleep_us(100000);
    }
}

static void v_killer(void *a)
{
    (void)a;
    if (v_obj == 0) {
        dsched_mutex_lock(&v_m, DSCHED_FOREVER);
    }
    dsched_sleep_until_us(100);
    if (v_obj == 0) {
        dsched_mutex_unlock(&v_m);
    } else if (v_obj == 1) {
        dsched_sem_give(&v_s, NULL);
    } else {
        uint32_t item = 1;
        dsched_queue_send(&v_q, &item, false, 0, NULL);
    }
    if (v_gap > 0) {
        sim_work((uint64_t)v_gap);
    }
    if (dsched_task_delete(v_task) == 0) {
        v_del = 1;
    }
    for (;;) {
        dsched_sleep_us(100000);
    }
}

static void test_a_deleted_waiter_does_not_take_the_result_it_gave_back(void)
{
    for (uint32_t cost = 0; cost < 2; cost++) {
        for (v_obj = 0; v_obj < 3; v_obj++) {
            unsigned n = cost != 0u ? 600u : 3000u;
            int lost = 0;
            int pend = 0;
            for (uint32_t s = 1; s <= n; s++) {
                begin_random(s, cost, NULL);
                v_gap = cost != 0u ? (int)(s % 4u) : 0;
                v_got = v_del = v_pend = 0;
                dsched_mutex_init(&v_m, false);
                dsched_sem_init(&v_s, 1, 0);
                dsched_queue_init(&v_q, v_qb, 4, 2);
                sim_spawn("killer", v_killer, NULL, 5, DSCHED_FIFO, 0);
                v_task = sim_spawn("victim", v_victim, NULL, 5, DSCHED_FIFO, 1);
                sim_run_until(2000);
                CHECK(sim_violation() == NULL);
                bool gone = v_obj == 0 ? v_m.depth != 0u : v_obj == 1 ? v_s.count == 0u : v_q.count == 0u;
                if (v_pend) {
                    pend++;
                    if (v_del && !v_got && gone) {
                        lost++;
                    }
                }
            }
            CHECK_INT(lost, 0);
            if (cost != 0u) {
                CHECK(pend > 0);
            }
        }
    }
}

/* --- A suspend that the victim's resume overtakes returns ------------------------------------------------ */

static dsched_task_t *e_victim;
static uint64_t e_ret;
static unsigned e_work;

static void e_run(void *a)
{
    (void)a;
    for (;;) {
        dsched_irq_t s = dsched_port_irq_off();
        sim_work(200);
        dsched_port_irq_restore(s);
        sim_work(e_work);
    }
}

static void e_suspender(void *a)
{
    (void)a;
    dsched_sleep_until_us(1100);
    dsched_task_suspend(e_victim);
    e_ret = sim_now();
    for (;;) {
        dsched_sleep_us(1000000);
    }
}

static void e_resumer(void *a)
{
    (void)a;
    dsched_sleep_until_us(1110);
    dsched_task_resume(e_victim);
}

/* The victim's core is masked for 200 us, so it takes the stop's interrupt late; a resume from the suspender's
 * own core comes first. The suspender kept waiting for the victim's next switch (which, for a task that computes,
 * never comes) at its own level, and the resumer could not run behind it. */
static void test_a_suspend_that_is_resumed_before_the_switch_returns(void)
{
    for (uint32_t s = 1; s <= 40; s++) {
        begin_random(s, 1, NULL);
        e_ret = 0;
        e_work = s % 5u;
        e_victim = sim_spawn("victim", e_run, NULL, 5, DSCHED_FIFO, 1);
        sim_spawn("suspender", e_suspender, NULL, 5, DSCHED_FIFO, 0);
        sim_spawn("resumer", e_resumer, NULL, 9, DSCHED_FIFO, 0);
        sim_run_until(100000);
        CHECK(sim_violation() == NULL);
        CHECK(e_ret != 0u && e_ret < 3000u);
    }
}

/* --- Tasks that delete each other ------------------------------------------------------------------------ */

static dsched_task_t *d_task[2];
static int d_done[2];

static void d_del(void *a)
{
    unsigned me = (unsigned)(uintptr_t)a;
    dsched_sleep_us(100);
    d_done[me] = 1;
    int r = dsched_task_delete(d_task[1u - me]);
    d_done[me] = 2 + (r != 0);
    for (;;) {
        dsched_sleep_us(1000);
    }
}

/* Each deletes the other at the same time. The one that claimed first finishes (it waits with its interrupts off, so
 * it cannot be stopped in the middle, and its victim is handed back); the other is claimed and never returns. A
 * victim claimed and left in no list for good was the fault. */
static void test_a_task_deleted_while_it_deletes_leaves_no_claimed_victim_behind(void)
{
    for (uint32_t cost = 0; cost < 2; cost++) {
        int stuck = 0;
        for (uint32_t s = 1; s <= 1500; s++) {
            begin_random(s, cost, NULL);
            d_done[0] = d_done[1] = 0;
            d_task[0] = sim_spawn("a", d_del, (void *)(uintptr_t)0, 5, DSCHED_FIFO, 0);
            d_task[1] = sim_spawn("b", d_del, (void *)(uintptr_t)1, 5, DSCHED_FIFO, 1);
            dsched_task_t *t0 = d_task[0];
            dsched_task_t *t1 = d_task[1];
            sim_run_until(5000);
            CHECK(sim_violation() == NULL);
            for (int i = 0; i < 2; i++) {
                const dsched_task_t *t = i == 0 ? t0 : t1;
                if (t->state == DSCHED_ST_ZOMBIE && !dsched_node_linked(&t->link)) {
                    stuck++;
                }
            }
        }
        CHECK_INT(stuck, 0);
    }
}

/* --- A stolen task shares ------------------------------------------------------------------------------- */

static uint64_t used[8];

static void hog(void *a)
{
    unsigned i = (unsigned)(uintptr_t)a;
    for (;;) {
        sim_work(100);
        used[i] += 100;
    }
}

/* Two equal round-robin "any" tasks, their home core busy with a higher task: the other core runs one of them.
 * It must share with the other: each gets a real part of the 500 ms. */
static void test_a_stolen_task_shares_the_core_with_its_equal_in_the_queue_it_left(void)
{
    memset(used, 0, sizeof used);
    sim_begin(1, NULL);
    dsched_task_t *a = sim_spawn("a", hog, (void *)1, 3, DSCHED_RR, DSCHED_CORE_ANY);
    sim_spawn("b", hog, (void *)2, 3, DSCHED_RR, DSCHED_CORE_ANY);
    sim_spawn("h", hog, (void *)0, 6, DSCHED_RR, (int)a->home);
    sim_run_until(500000);
    CHECK(sim_violation() == NULL);
    CHECK(used[1] > 100000u);
    CHECK(used[2] > 100000u);
}

static dsched_sem_t sh_g;
static uint64_t sh_high_at;

static void sh_high(void *a)
{
    (void)a;
    dsched_sem_take(&sh_g, DSCHED_FOREVER);
    sh_high_at = sim_now();
    for (;;) {
        sim_work(100);
    }
}

static void sh_give(void *a)
{
    (void)a;
    dsched_sem_give(&sh_g, NULL);
}

/* A lower "any" task holds the other core while a higher one, woken on the home core that a higher pinned task
 * keeps busy, waits in the home queue: it takes the core from the lower one within a bounded time. */
static void test_a_higher_any_task_does_not_wait_behind_a_lower_one_on_the_other_core(void)
{
    memset(used, 0, sizeof used);
    sh_high_at = 0;
    sim_begin(1, NULL);
    dsched_sem_init(&sh_g, 1, 0);
    dsched_task_t *hi = sim_spawn("high", sh_high, NULL, 5, DSCHED_RR, DSCHED_CORE_ANY);
    sim_spawn("low", hog, (void *)1, 2, DSCHED_RR, DSCHED_CORE_ANY);
    sim_spawn("h", hog, (void *)0, 6, DSCHED_RR, (int)hi->home);
    sim_at(5000, 0, sh_give, NULL);
    sim_run_until(300000);
    CHECK(sim_violation() == NULL);
    CHECK(sh_high_at != 0u && sh_high_at < 5000u + 2000u);
}

/* --- Offers on three cores and more ----------------------------------------------------------------------- */

#if DSCHED_SIM_CORES >= 4
static dsched_task_t *o_sp;
static uint64_t o_ran[3];

static void o_burst(void *a)
{
    sim_work(50);
    o_ran[(uintptr_t)a] = sim_now();
}

static void o_make(void *a)
{
    (void)a;
    dsched_task_cfg_t c = cfg_of("p1", o_burst, (void *)1, 5, DSCHED_FIFO, 3);
    dsched_sleep_us(100);
    c.allowed = (1u << 3) | (1u << 1);
    o_sp = sim_spawn_cfg(&c);
    c = cfg_of("p2", o_burst, (void *)2, 5, DSCHED_FIFO, 3);
    c.allowed = (1u << 3) | (1u << 2);
    sim_spawn_cfg(&c);
}

/* Two "any" tasks queue on core 3, which a higher task keeps busy: the first may run on cores 1 and 3 only, both
 * busy with higher tasks, the second on core 2, idle. Only the first was offered, and it fits nowhere: the second
 * waited beside a sleeping core. */
static void test_the_next_any_task_is_offered_when_the_first_cannot_use_the_idle_core(void)
{
    memset(o_ran, 0, sizeof o_ran);
    sim_begin(1, NULL);
    sim_spawn("h3", hog, (void *)3, 9, DSCHED_FIFO, 3);
    sim_spawn("h1", hog, (void *)4, 9, DSCHED_FIFO, 1);
    sim_spawn("make", o_make, NULL, 20, DSCHED_FIFO, 0);
    sim_run_until(100000);
    CHECK(sim_violation() == NULL);
    CHECK(o_ran[2] != 0u && o_ran[2] < 1000u);
}

static dsched_task_t *w_v;
static dsched_sem_t w_g;
static uint64_t w_ran;

static void w_victim(void *a)
{
    (void)a;
    dsched_sleep_until_us(1000);
    dsched_irq_t s = dsched_port_irq_off();
    sim_work(300);
    dsched_port_irq_restore(s);
    for (;;) {
        sim_work(1000);
    }
}

static void w_stop(void *a)
{
    (void)a;
    dsched_sleep_until_us(1100);
    dsched_task_suspend(w_v);
    for (;;) {
        dsched_sleep_us(1000000);
    }
}

static void w_resume(void *a)
{
    (void)a;
    dsched_sleep_until_us(1150);
    dsched_task_resume(w_v);
    for (;;) {
        sim_work(1000);
    }
}

static void w_any(void *a)
{
    (void)a;
    dsched_sem_take(&w_g, DSCHED_FOREVER);
    w_ran = sim_now();
    for (;;) {
        dsched_sleep_us(1000000);
    }
}

static void w_give(void *a)
{
    (void)a;
    dsched_sem_give(&w_g, NULL);
}

/* An "any" task woken while the task of its core is stopped and resumed, the core's switch still pending: the
 * wake that finds the task still on its core must still offer the core's queue to the idle cores. */
static void test_an_any_task_woken_while_its_core_is_in_a_stop_is_offered(void)
{
    for (uint32_t s = 1; s <= 40; s++) {
        begin_random(s, 1, NULL);
        w_ran = 0;
        dsched_sem_init(&w_g, 1, 0);
        w_v = sim_spawn("v", w_victim, NULL, 9, DSCHED_FIFO, 3);
        sim_spawn("stop", w_stop, NULL, 5, DSCHED_FIFO, 0);
        sim_spawn("resume", w_resume, NULL, 9, DSCHED_FIFO, 1);
        sim_spawn("any", w_any, NULL, 5, DSCHED_FIFO, DSCHED_CORE_ANY);
        sim_at(1130, 0, w_give, NULL);
        sim_run_until(50000);
        CHECK(sim_violation() == NULL);
        CHECK(w_ran != 0u);
    }
}
#endif

/* --- A stack limit stopped a push ------------------------------------------------------------------------- */

static unsigned sf_hook_n;
static dsched_task_t *sf_hook_t;
static unsigned long sf_canary;
static unsigned long sf_other;
static dsched_task_t *sf_victim;
static dsched_task_t sf_svc;
static uint8_t sf_svc_stack[SIM_STACK_BYTES] __attribute__((aligned(16)));
static unsigned long sf_canary_then, sf_other_then;

static void sf_mark(void *a)
{
    (void)a;
    sf_canary_then = sf_canary;
    sf_other_then = sf_other;
}

static bool sf_hook(dsched_task_t *t)
{
    sf_hook_n++;
    sf_hook_t = t;
    return true;
}

static unsigned sf_dead_n;
static dsched_task_t *sf_dead_t;

static void sf_dead(dsched_task_t *t)
{
    sf_dead_n++;
    sf_dead_t = t;
}

static const dsched_hooks_t sf_hooks = { .stack_overflow = sf_hook, .task_dead = sf_dead };

static void sf_run(void *a)
{
    (void)a;
    for (;;) {
        sf_canary++;
        sim_work(100);
    }
}

static void sf_peer(void *a)
{
    (void)a;
    for (;;) {
        sf_other++;
        sim_work(100);
    }
}

static void sf_fault(void *a)
{
    (void)a;
    dsched_stack_fault();
    dsched_port_switch_request();
}

/* The port's fault handler found that the hardware stopped a push of the current task at its stack limit: the task
 * has no saved frame. It never runs again, the hook gets its name once, the other task goes on, and it is reaped. */
static void test_a_task_stopped_by_the_stack_limit_never_runs_again_on_either_core(void)
{
    for (unsigned c = 0; c < NC; c++) {
        for (uint32_t s = 1; s <= 20; s++) {
            begin_random(s, s & 1u, &sf_hooks);
            sf_hook_n = sf_dead_n = 0;
            sf_hook_t = NULL;
            sf_canary = sf_other = 0;
            dsched_service_start(&sf_svc, sf_svc_stack, sizeof sf_svc_stack, "timer");
            sf_victim = sim_spawn("victim", sf_run, NULL, 5, DSCHED_FIFO, (int)c);
            sim_spawn("peer", sf_peer, NULL, 5, DSCHED_FIFO, (int)((c + 1u) % NC));
            sim_at(1000, c, sf_fault, NULL);
            sim_at(1500, c, sf_mark, NULL);
            sim_run_until(3000);
            CHECK(sim_violation() == NULL);
            CHECK_INT((int)sf_hook_n, 1);
            CHECK(sf_hook_t == sf_victim);
            CHECK(sf_canary == sf_canary_then);
            CHECK(sf_other > sf_other_then);
            CHECK_INT((int)sf_dead_n, 1);
            CHECK(sf_dead_t == sf_victim);
        }
    }
}

static dsched_evgrp_t eg;
static dsched_task_t *eg_w[24];
static int eg_ok[24];
static bool eg_set_done;

static void eg_wait(void *a)
{
    unsigned i = (unsigned)(uintptr_t)a;
    uint32_t seen = 0;
    if (dsched_evgrp_wait(&eg, 1u, false, false, DSCHED_FOREVER, &seen) == 0 && seen == 1u) {
        eg_ok[i] = 1;
    }
    for (;;) {
        dsched_sleep_us(100000);
    }
}

static void eg_setter(void *a)
{
    (void)a;
    dsched_sleep_until_us(1000);
    dsched_evgrp_set(&eg, 1u, NULL);
    eg_set_done = true;
}

static void eg_killer(void *a)
{
    (void)a;
    dsched_sleep_until_us(1000);
    dsched_task_delete(eg_w[3]);
    dsched_task_suspend(eg_w[17]);
    dsched_task_resume(eg_w[17]);
}

/* One set wakes 24 waiters in batches with the lock open between them. A waiter that another core deletes, or
 * stops and resumes, while it waits in the batch, leaves it as from any wait list and the rest are all woken. */
static void test_a_set_that_wakes_many_in_batches_wakes_every_waiter(void)
{
    for (uint32_t s = 1; s <= 200; s++) {
        begin_random(s, s & 1u, NULL);
        dsched_evgrp_init(&eg);
        memset(eg_ok, 0, sizeof eg_ok);
        eg_set_done = false;
        for (uintptr_t i = 0; i < 24; i++) {
            eg_w[i] = sim_spawn("w", eg_wait, (void *)i, (uint8_t)(5 + i % 3), DSCHED_FIFO, 1);
        }
        sim_spawn("setter", eg_setter, NULL, 30, DSCHED_FIFO, 0);
        if (s % 2u == 0u) {
            sim_spawn("killer", eg_killer, NULL, 40, DSCHED_FIFO, 1);
        }
        sim_run_until(20000);
        CHECK(sim_violation() == NULL);
        CHECK(eg_set_done);
        int n = 0;
        for (int i = 0; i < 24; i++) {
            n += eg_ok[i];
        }
        CHECK(n >= 22 && (s % 2u == 0u || n == 24));
    }
}

static dsched_task_t *ed_victim;
static unsigned ed_early, ed_dead_before_return, ed_calls;
static int ed_rc;
static uint32_t ed_jit;

static void ed_ender(void *a)
{
    (void)a;
    dsched_sleep_us(50);
    dsched_task_exit();
}

static void ed_deleter(void *a)
{
    (void)a;
    dsched_sleep_us(100 + (uint64_t)ed_jit);
    unsigned before = sf_dead_n;
    ed_rc = dsched_task_delete(ed_victim);
    if (ed_rc != 0) {
        ed_calls++;
        ed_early += ed_victim->state == DSCHED_ST_ZOMBIE;
        dsched_service_start(&sf_svc, sf_svc_stack, sizeof sf_svc_stack, "timer");
        dsched_task_wait_dead(ed_victim);
        ed_dead_before_return += sf_dead_n > before && sf_dead_t == ed_victim;
    }
    for (;;) {
        dsched_sleep_us(1000);
    }
}

/* A delete aimed at a task that is ending itself on another core is refused, and the caller, whose task block and
 * stack are its own, must not reuse them until the reaper let go: dsched_task_wait_dead returns after the task is
 * reaped. Without it the victim was still on its core or in the zombie list when the delete returned. */
static void test_a_delete_of_a_task_that_ends_itself_can_wait_until_it_is_reaped(void)
{
    ed_early = ed_dead_before_return = ed_calls = 0;
    for (uint32_t s = 1; s <= 200; s++) {
        begin_random(s, s & 1u, &sf_hooks);
        ed_jit = s % 20u;
        sf_dead_n = 0;
        sf_dead_t = NULL;
        ed_victim = sim_spawn("ender", ed_ender, NULL, 5, DSCHED_FIFO, 1);
        sim_spawn("deleter", ed_deleter, NULL, 5, DSCHED_FIFO, 0);
        sim_run_until(5000);
        CHECK(sim_violation() == NULL);
    }
    CHECK(ed_calls > 0u);
    CHECK(ed_early > 0u);
    CHECK_INT((int)ed_dead_before_return, (int)ed_calls);
}

static uint32_t bc_jit;

static void bc_waiter(void *a)
{
    (void)a;
    dsched_sleep_until_us(100);
    (void)dsched_evgrp_wait(&bc_group, 1u, true, false, DSCHED_FOREVER, NULL);
    for (;;) {
        dsched_sleep_us(1000);
    }
}

static void bc_killer(void *a)
{
    (void)a;
    dsched_sleep_until_us(100 + bc_jit);
    (void)dsched_evgrp_set(&bc_group, 1u, NULL);
    (void)dsched_task_delete(bc_victim);
    for (;;) {
        dsched_sleep_us(1000);
    }
}

/* The victim reaches its wait while another core claims it. A task claimed before it took the lock took the bit it
 * waits for and cleared it (clear_on_exit), and the bit was lost: the claim saw the bit set and no waiter had
 * taken it, yet it was gone at the end. The gate at the head of the wait keeps a claimed task from taking it. */
static void test_a_claimed_task_entering_an_event_wait_does_not_clear_the_bit(void)
{
    unsigned lost = 0, claims = 0;
    for (uint32_t cost = 0; cost < 2; cost++) {
        for (uint32_t s = 1; s <= 600; s++) {
            begin_random(s, cost, NULL);
            dsched_evgrp_init(&bc_group);
            bc_jit = s % 4u;
            bc_at_claim = 0;
            bc_victim = sim_spawn("v", bc_waiter, NULL, 5, DSCHED_FIFO, 1);
            sim_spawn("k", bc_killer, NULL, 5, DSCHED_FIFO, 0);
            sim_run_until(3000);
            CHECK(sim_violation() == NULL);
            if ((bc_at_claim & 1u) != 0u) {
                claims++;
                lost += (bc_group.bits & 1u) == 0u;
            }
        }
    }
    CHECK(claims > 0u);
    CHECK_INT((int)lost, 0);
}

/* A core's idle task has no frame to resume either, and neither has the service task: the hook is told, then the
 * core stops (a panic). On each core; the idle task of the other cores is not the victim. */
static void test_a_stack_fault_of_an_idle_task_is_fatal_on_either_core(void)
{
    for (unsigned c = 0; c < NC; c++) {
        begin_random(1, 0, &sf_hooks);
        sf_hook_n = 0;
        sim_spawn("peer", sf_peer, NULL, 5, DSCHED_FIFO, (int)((c + 1u) % NC));
        sim_at(1000, c, sf_fault, NULL);
        sim_run_until(3000);
        const char *v = sim_violation();
        CHECK(v != NULL && strstr(v, "stack fault of an idle or service task") != NULL);
        CHECK_INT((int)sf_hook_n, 1);
    }
}

static dsched_timer_t sf_timer;

static void sf_timer_cb(void *a)
{
    (void)a;
    dsched_stack_fault();
    dsched_port_switch_request();
}

static void test_a_stack_fault_of_the_service_task_is_fatal(void)
{
    begin_random(1, 0, &sf_hooks);
    sf_hook_n = 0;
    dsched_service_start(&sf_svc, sf_svc_stack, sizeof sf_svc_stack, "timer");
    dsched_timer_init(&sf_timer, sf_timer_cb, NULL);
    dsched_timer_start(&sf_timer, 500, 0);
    sim_spawn("peer", sf_peer, NULL, 5, DSCHED_FIFO, 0);
    sim_run_until(3000);
    const char *v = sim_violation();
    CHECK(v != NULL && strstr(v, "stack fault of an idle or service task") != NULL);
    CHECK_INT((int)sf_hook_n, 1);
}

#endif

int main(void)
{
    test_a_token_that_a_give_reported_is_never_lost();
    test_a_peer_of_a_nice_minus_twenty_task_runs_under_a_fast_preemptor();
#if DSCHED_SIM_CORES > 1
    test_a_deleted_waiter_does_not_take_the_result_it_gave_back();
    test_a_suspend_that_is_resumed_before_the_switch_returns();
    test_a_task_deleted_while_it_deletes_leaves_no_claimed_victim_behind();
    test_a_stolen_task_shares_the_core_with_its_equal_in_the_queue_it_left();
    test_a_higher_any_task_does_not_wait_behind_a_lower_one_on_the_other_core();
#if DSCHED_SIM_CORES >= 4
    test_the_next_any_task_is_offered_when_the_first_cannot_use_the_idle_core();
    test_an_any_task_woken_while_its_core_is_in_a_stop_is_offered();
#endif
    test_a_task_stopped_by_the_stack_limit_never_runs_again_on_either_core();
    test_a_set_that_wakes_many_in_batches_wakes_every_waiter();
    test_a_delete_of_a_task_that_ends_itself_can_wait_until_it_is_reaped();
    test_a_claimed_task_entering_an_event_wait_does_not_clear_the_bit();
    test_a_stack_fault_of_an_idle_task_is_fatal_on_either_core();
    test_a_stack_fault_of_the_service_task_is_fatal();
#endif
    return t_report("test_dsched_core3");
}
