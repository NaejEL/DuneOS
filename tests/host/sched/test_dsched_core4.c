/* The faults of the fourth independent review (REVIEW-4). Same shape as test_dsched_core3.c: the stopper is on
 * ANOTHER core than its victim, and the kernel costs virtual time (sim_cfg_t.kernel_cost_us), so the windows of
 * dsched_internal.h stay open for as long as the schedule keeps them open. Each case runs at costs 0, 1 and 4. */
#include <stdio.h>
#include <stdlib.h>

#include "class_test.h"
#include "sched_s2.h"

static const uint32_t costs[3] = { 0u, 1u, 4u };

static void begin_cost(uint32_t cost)
{
    sim_cfg_t k;
    memset(&k, 0, sizeof k);
    k.seed = 1;
    k.kernel_cost_us = cost;
    sim_reset(&k);
}

/* --- Finding 4: the length of the holds ------------------------------------------------------------------- */

/* A queue item is copied with the lock held; its size has a bound (DSCHED_QUEUE_ITEM_MAX), because one of 1 KiB held
 * the lock for 5,685 estimated cycles against a limit of 2,400. */
static void test_a_queue_item_has_a_largest_size(void)
{
    static dsched_queue_t q;
    static uint8_t buf[2u * (DSCHED_QUEUE_ITEM_MAX + 1u)];
    begin_cost(0);
    CHECK_INT(dsched_queue_init(&q, buf, DSCHED_QUEUE_ITEM_MAX, 2), 0);
    CHECK_INT(dsched_queue_init(&q, buf, DSCHED_QUEUE_ITEM_MAX + 1u, 2), -DSCHED_EINVAL);
    CHECK_INT(dsched_queue_init(&q, buf, 1024, 2), -DSCHED_EINVAL);
}

static dsched_evgrp_t d_group;
static unsigned long d_locks;
static int d_woken, d_timed_out;
static uint32_t d_bits_seen;
static dsched_task_t *d_task[40];

static void d_waiter(void *a)
{
    (void)a;
    uint32_t bits = 0xffu;
    int r = dsched_evgrp_wait(&d_group, 1u, false, false, DSCHED_FOREVER, &bits);
    d_woken++;
    d_timed_out += r == -DSCHED_ETIMEDOUT;
    d_bits_seen |= bits;
    for (;;) {
        dsched_sleep_us(1000000);
    }
}

static void d_destroyer(void *a)
{
    (void)a;
    dsched_sleep_us(500);
    unsigned long before = sim_lock_epoch();
    dsched_evgrp_deinit(&d_group);
    d_locks = sim_lock_epoch() - before;
    for (;;) {
        dsched_sleep_us(1000000);
    }
}

/* Destroying a group woke every waiter in one hold: 37,679 estimated cycles with 32 of them. They are woken in
 * batches now, one lock hold each, and every one still gets its timeout and no bits. */
static void test_a_group_destroyed_with_waiters_wakes_them_in_holds_of_their_own(void)
{
    for (unsigned ci = 0; ci < 3; ci++) {
        begin_cost(costs[ci]);
        dsched_evgrp_init(&d_group);
        d_woken = d_timed_out = 0;
        d_bits_seen = 0;
        for (unsigned i = 0; i < 32; i++) {
            d_task[i] = sim_spawn("w", d_waiter, NULL, (uint8_t)(5 + i % 4), DSCHED_FIFO, (int)(i % NC));
        }
        sim_spawn("d", d_destroyer, NULL, 40, DSCHED_FIFO, 0);
        sim_run_until(20000);
        CHECK(sim_violation() == NULL);
        CHECK_INT(d_woken, 32);
        CHECK_INT(d_timed_out, 32);
        CHECK_INT((int)d_bits_seen, 0);
#if DSCHED_SIM_CORES > 1
        CHECK(d_locks >= 32u);
#endif
    }
}

/* More demoted tasks than one walk of the queue visits all end their windows at the same time: each is promoted,
 * the walk goes on at the next timer interrupt, and `dem_cur` is back to NULL when it is done. */
static dsched_task_t *h_task[24];

static void h_spin(void *a)
{
    (void)a;
    for (;;) {
        sim_work(50);
    }
}

static void test_demoted_tasks_beyond_one_walk_of_the_queue_are_all_promoted_in_their_window(void)
{
    for (unsigned ci = 0; ci < 3; ci++) {
        begin_cost(costs[ci]);
        for (unsigned i = 0; i < 24; i++) {
            dsched_task_cfg_t c = cfg_of("h", h_spin, NULL, (uint8_t)(DSCHED_LEVEL_HARD_MIN + i % 3u), DSCHED_FIFO, 0);
            c.budget_us = 100;
            c.period_us = 10000;
            h_task[i] = sim_spawn_cfg(&c);
            CHECK(h_task[i] != NULL);
        }
        sim_run_until(95000);
        CHECK(sim_violation() == NULL);
        for (unsigned i = 0; i < 24; i++) {
            /* One budget is spent in each of the nine windows that have ended. */
            CHECK(dsched_task_overruns(h_task[i]) >= 8u);
        }
        sim_run_until(96000);
        CHECK(dsched_g.core[0].dem_cur == NULL || dsched_g.core[0].dem_next <= sim_now() + 10000u);
    }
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

/* --- Finding 1: a non-blocking call made masked by a task the other core stops ---------------------------- */

enum { M_QUEUE, M_SEM, M_TRYLOCK, M_EVGRP, M_KINDS };
enum { S_SUSPEND, S_DELETE, S_KINDS };

static dsched_task_t *m_victim;
static dsched_queue_t m_q;
static uint32_t m_qb[64];
static dsched_sem_t m_sem;
static dsched_mutex_t m_mx;
static dsched_evgrp_t m_ev;
static int m_kind, m_how;
static uint32_t m_jit;
static uint64_t m_back;
static volatile uint32_t m_prog, m_took, m_failed_while_stopped;
static uint32_t m_prog_at_back;

static void m_victim_main(void *a)
{
    (void)a;
    for (;;) {
        dsched_irq_t s = dsched_port_irq_off();
        m_prog++;
        sim_work(20);
        int r = -1;
        uint32_t v;
        if (m_kind == M_QUEUE) {
            r = dsched_queue_receive(&m_q, &v, 0);
        } else if (m_kind == M_SEM) {
            r = dsched_sem_take(&m_sem, 0);
        } else if (m_kind == M_TRYLOCK) {
            r = dsched_mutex_lock(&m_mx, 0);
            if (r == 0) {
                dsched_mutex_unlock(&m_mx);
            }
        } else {
            r = dsched_evgrp_wait(&m_ev, 1u, false, false, 0, NULL);
        }
        if (r == 0) {
            m_took++;
        }
        sim_work(5);
        dsched_port_irq_restore(s);
        sim_work(20);
    }
}

static void m_stopper_main(void *a)
{
    (void)a;
    dsched_sleep_until_us(1000u + m_jit);
    int r = m_how == S_SUSPEND ? dsched_task_suspend(m_victim) : dsched_task_delete(m_victim);
    m_back = r == 0 ? sim_now() : 1u;
    m_prog_at_back = m_prog;
    for (;;) {
        dsched_sleep_us(1000000);
    }
}

/* The stop used to wait for a switch that the victim's masked section forbids, while the victim's gate waited for
 * the stopper to be done: both cores masked for good (24 to 26 of 60 runs). Now the call that finds its task
 * stopped inside a critical section takes nothing and answers "would block" (-ETIMEDOUT, -EBUSY for a trylock);
 * the stop takes effect when the section ends. */
static void test_a_nonblocking_call_in_a_critical_section_does_not_hang_the_core_that_stops_the_task(void)
{
    /* Not at cost 0: the stopper waits masked, which takes no virtual time there, and the victim's masked work
     * never ends in the simulator: a livelock of the simulated clock, which no real core has. */
    for (unsigned ci = 1; ci < 3; ci++) {
        for (m_kind = 0; m_kind < M_KINDS; m_kind++) {
            for (m_how = 0; m_how < S_KINDS; m_how++) {
                unsigned hang = 0, moved = 0, lost = 0;
                for (uint32_t s = 1; s <= 60; s++) {
                    begin_random(s, costs[ci], NULL);
                    dsched_queue_init(&m_q, m_qb, 4, 64);
                    for (uint32_t i = 0; i < 64u; i++) {
                        dsched_queue_send(&m_q, &i, false, 0, NULL);
                    }
                    dsched_sem_init(&m_sem, 100000, 100000);
                    dsched_mutex_init(&m_mx, false);
                    dsched_evgrp_init(&m_ev);
                    dsched_evgrp_set(&m_ev, 1u, NULL);
                    m_took = 0;
                    m_prog = 0;
                    m_back = 0;
                    m_jit = s % 45u;
                    m_victim = sim_spawn("v", m_victim_main, NULL, 5, DSCHED_FIFO, 1);
                    sim_spawn("k", m_stopper_main, NULL, 5, DSCHED_FIFO, 0);
                    sim_run_until(8000);
                    CHECK(sim_violation() == NULL);
                    if (m_back == 0u) {
                        hang++;
                        continue;
                    }
                    if (m_prog != m_prog_at_back) {
                        moved++;
                    }
                    if (m_kind == M_QUEUE) {
                        lost += (64u - m_q.count) != m_took;
                    } else if (m_kind == M_SEM) {
                        lost += (100000u - m_sem.count) != m_took;
                    }
                }
                if (hang != 0u || moved != 0u || lost != 0u) {
                    fprintf(stderr, "  kind %d how %d cost %u: hang %u, ran after the stop %u, lost %u\n", m_kind, m_how, costs[ci], hang, moved, lost);
                }
                CHECK_INT((int)hang, 0);
                CHECK_INT((int)moved, 0);
                CHECK_INT((int)lost, 0);
            }
        }
    }
}

#if DSCHED_SIM_CORES >= 4

/* --- Finding 2: an "any" task woken while its core's task is stopped, and the task is then resumed -------- */

static uint64_t o_ran;
static dsched_sem_t o_sem;
static dsched_task_t *o_victim;

static void o_victim_main(void *a)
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

static void o_stopper(void *a)
{
    (void)a;
    dsched_sleep_until_us(1100);
    dsched_task_suspend(o_victim);
    for (;;) {
        sim_work(1000);
    }
}

static void o_resumer(void *a)
{
    (void)a;
    dsched_sleep_until_us(1150);
    dsched_task_resume(o_victim);
    for (;;) {
        sim_work(1000);
    }
}

static void o_give(void *a)
{
    (void)a;
    dsched_sem_give(&o_sem, NULL);
}

static void o_any(void *a)
{
    (void)a;
    dsched_sem_take(&o_sem, DSCHED_FOREVER);
    o_ran = sim_now();
    for (;;) {
        dsched_sleep_us(1000000);
    }
}

static void o_busy(void *a)
{
    (void)a;
    for (;;) {
        sim_work(1000);
    }
}

/* The "any" task P is queued behind V on V's core, and V's core was about to switch (V is stopped, in a masked
 * section), so P was not offered to the idle core 2. V is resumed, the core no longer switches, and nobody asked
 * again: P waited behind V for ever (40 of 40). A wake of a task still on its core asks the question again. */
static void test_an_any_task_waiting_behind_a_stopped_task_is_offered_again_when_that_task_is_resumed(void)
{
    /* Not at cost 0, for the reason given at finding 1: the stop waits masked for a section that takes time. */
    for (unsigned ci = 1; ci < 3; ci++) {
        int bad = 0;
        for (uint32_t s = 1; s <= 40; s++) {
            begin_random(s, costs[ci], NULL);
            o_ran = 0;
            dsched_sem_init(&o_sem, 1, 0);
            o_victim = sim_spawn("V", o_victim_main, NULL, 9, DSCHED_FIFO, 3);
            sim_spawn("S", o_stopper, NULL, 5, DSCHED_FIFO, 0);
            sim_spawn("R", o_resumer, NULL, 9, DSCHED_FIFO, 1);
            sim_spawn("w1", o_busy, NULL, 1, DSCHED_ORDINARY, 1);
            sim_spawn("P", o_any, NULL, 5, DSCHED_FIFO, -1);
            sim_at(1130, 1, o_give, NULL);
            sim_run_until(50000);
            CHECK(sim_violation() == NULL);
            bad += o_ran == 0u;
        }
        if (bad != 0) {
            fprintf(stderr, "  cost %u: the any task never ran in %d of 40\n", costs[ci], bad);
        }
        CHECK_INT(bad, 0);
    }
}

/* --- Finding 3: equal "any" tasks of several busy cores take turns on the idle one ------------------------- */

static uint64_t u_used[8];

static void u_hog(void *a)
{
    for (;;) {
        sim_work(100);
        u_used[(uintptr_t)a] += 100;
    }
}

/* The steal looked at core 0's queue first, always: tasks of the cores 1, 2 and 3 got 499.9, 0 and 0 ms of 500,
 * and the task of the app role none beside one of the io role. */
static void test_equal_any_tasks_of_busy_cores_take_turns_on_the_idle_core(void)
{
    for (unsigned ci = 0; ci < 3; ci++) {
        begin_cost(costs[ci]);
        memset(u_used, 0, sizeof u_used);
        for (unsigned c = 1; c < 4; c++) {
            sim_spawn("H", o_busy, NULL, 9, DSCHED_RR, (int)c);
        }
        for (unsigned c = 1; c < 4; c++) {
            dsched_task_cfg_t g = cfg_of("a", u_hog, (void *)(uintptr_t)c, 3, DSCHED_RR, (int)c);
            g.allowed = 15;
            sim_spawn_cfg(&g);
        }
        sim_run_until(500000);
        CHECK(sim_violation() == NULL);
        for (unsigned c = 1; c < 4; c++) {
            if (u_used[c] < 100000u) {
                fprintf(stderr, "  cost %u: task of core %u got %llu us of 500000\n", costs[ci], c, (unsigned long long)u_used[c]);
            }
            CHECK(u_used[c] >= 100000u);
        }

        begin_cost(costs[ci]);
        memset(u_used, 0, sizeof u_used);
        for (unsigned c = 0; c < 4; c++) {
            if (c != 1u) {
                sim_spawn("H", o_busy, NULL, 9, DSCHED_RR, (int)c);
            }
        }
        for (unsigned r = 0; r < 2; r++) {
            dsched_task_cfg_t g = cfg_of("a", u_hog, (void *)(uintptr_t)(r + 1u), 3, DSCHED_RR, -1);
            g.role = r != 0u ? DSCHED_ROLE_IO : DSCHED_ROLE_APP;
            sim_spawn_cfg(&g);
        }
        sim_run_until(500000);
        CHECK(sim_violation() == NULL);
        for (unsigned r = 1; r < 3; r++) {
            if (u_used[r] < 100000u) {
                fprintf(stderr, "  cost %u: role task %u got %llu us of 500000\n", costs[ci], r, (unsigned long long)u_used[r]);
            }
            CHECK(u_used[r] >= 100000u);
        }
    }
}

#endif

/* --- Finding 5: a caller-owned block is the caller's again when the reaper's hook has returned ------------- */

static dsched_task_t w_dead;
static uint8_t w_stack[SIM_STACK_BYTES] __attribute__((aligned(16)));
static uint32_t w_cost;
static uint32_t s_jit_seed;
static int w_back, w_hook_started, w_hook_done, w_early, w_refused;

static void w_hook(dsched_task_t *t)
{
    if (t == &w_dead) {
        w_hook_started = 1;
        sim_work(5);
        w_hook_done = 1;
    }
}

static const dsched_hooks_t w_hooks = { .task_dead = w_hook };

static void w_victim(void *a)
{
    (void)a;
    dsched_sleep_us(100);
    dsched_task_exit();
}

static void w_deleter(void *a)
{
    (void)a;
    dsched_sleep_until_us(100u + (uint32_t)(s_jit_seed % (9u + 6u * w_cost)));
    if (dsched_task_delete(&w_dead) != 0) {
        w_refused++;
        dsched_task_wait_dead(&w_dead);
        if (!w_hook_done) {
            w_early++;
        }
    }
    w_back = 1;
    for (;;) {
        dsched_sleep_us(100000);
    }
}

/* The reaper made the block FREE and then called the hook, so the wait for a block that the caller owns returned
 * while the hook still read it, and the caller reused it: 5 of 5,694 runs at cost 0. The hook is slow here (5 us). */
static void test_a_wait_for_a_task_that_ended_itself_returns_after_the_hook_has_returned(void)
{
    for (unsigned ci = 0; ci < 3; ci++) {
        w_early = w_refused = 0;
        for (uint32_t s = 1; s <= 6000; s++) {
            w_back = w_hook_started = w_hook_done = 0;
            w_cost = costs[ci];
            s_jit_seed = s;
            begin_random(s, costs[ci], &w_hooks);
            s2_service();
            dsched_task_cfg_t c = cfg_of("V", w_victim, NULL, 5, DSCHED_FIFO, 1);
            c.stack = w_stack;
            c.stack_size = sizeof w_stack;
            dsched_task_init(&w_dead, &c);
            sim_spawn("K", w_deleter, NULL, (uint8_t)(s % 2u ? 5 : 60), DSCHED_FIFO, 0);
            sim_run_until(3000);
            CHECK(sim_violation() == NULL);
        }
        if (w_early != 0) {
            fprintf(stderr, "  cost %u: %d of %d waits returned before the hook had returned\n", costs[ci], w_early, w_refused);
        }
        CHECK(w_refused > 0);
        CHECK_INT(w_early, 0);
    }
}

#endif

int main(void)
{
    test_a_queue_item_has_a_largest_size();
    test_a_group_destroyed_with_waiters_wakes_them_in_holds_of_their_own();
    test_demoted_tasks_beyond_one_walk_of_the_queue_are_all_promoted_in_their_window();
#if DSCHED_SIM_CORES > 1
    test_a_nonblocking_call_in_a_critical_section_does_not_hang_the_core_that_stops_the_task();
    test_a_wait_for_a_task_that_ended_itself_returns_after_the_hook_has_returned();
#if DSCHED_SIM_CORES >= 4
    test_an_any_task_waiting_behind_a_stopped_task_is_offered_again_when_that_task_is_resumed();
    test_equal_any_tasks_of_busy_cores_take_turns_on_the_idle_core();
#endif
#endif
    return t_report("test_dsched_core4");
}
