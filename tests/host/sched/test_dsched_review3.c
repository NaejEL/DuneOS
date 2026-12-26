/* SCHED-01 S5, third review: stop and delete from the other core with a cost for kernel code, a result given back to a
 * task that is deleted, suspend against a resume, the "any" tasks of a 3+ core queue, and the mutations of the review
 * that no suite killed. Every test names the fault it is about; the seeds make the schedules of the simulator
 * (its chooser) random but repeatable. */
#include "class_test.h"
#include "sched_s2.h"

static uint32_t rs;

static int chr_(unsigned n, const sim_action_t *a, void *u)
{
    (void)a;
    (void)u;
    rs = rs * 1103515245u + 12345u;
    return n == 1 ? 0 : (int)(((rs >> 16) & 0x7fffu) % n);
}

__attribute__((unused)) static void begin_rand(uint32_t seed, uint32_t cost, const dsched_hooks_t *hk)
{
    sim_cfg_t k;
    memset(&k, 0, sizeof k);
    k.chooser = chr_;
    k.kernel_cost_us = cost;
    k.hooks = hk;
    rs = seed * 7919u;
    sim_reset(&k);
}

#define FOREVER_SLEEP for (;;) { dsched_sleep_us(1000000); }

/* ---- A result given back to a task that is then deleted from the other core stays given back ---- */

#if DSCHED_SIM_CORES > 1
static dsched_task_t *dv;
static dsched_mutex_t dm;
static dsched_sem_t   dse;
static dsched_queue_t dq;
static uint32_t       dqb[2];
static int            d_obj, d_got, d_del, d_gap;

/* A result the victim had already taken when the delete claimed it went with the victim, rightly: for a mutex that is C2 (the locks a
 * deleted task held stay held), for a token or an item the victim consumed and had not yet noted. Only a result still waiting for the
 * victim (it was in the wait list, or handed to it) must come back. The delete says which in its own locked section, so no other core
 * can change it between the look and the claim. The first such loss of a token or an item is at seed 416 at cost 1. */
static int d_past;

void dsched_check_delete_begun(const dsched_task_t *t)
{
    if (t == dv) {
        d_past = t->wait == NULL && (t->wait_kind & DSCHED_WK_HANDED) == 0u;
    }
}

static void d_victim(void *a)
{
    (void)a;
    uint32_t v;
    int r = d_obj == 0 ? dsched_mutex_lock(&dm, DSCHED_FOREVER)
          : d_obj == 1 ? dsched_sem_take(&dse, DSCHED_FOREVER)
                       : dsched_queue_receive(&dq, &v, DSCHED_FOREVER);
    if (r == 0) {
        d_got = 1;
        if (d_obj == 0) {
            (void)dsched_mutex_unlock(&dm);
        }
    }
    FOREVER_SLEEP
}

static void d_killer(void *a)
{
    (void)a;
    if (d_obj == 0) {
        (void)dsched_mutex_lock(&dm, DSCHED_FOREVER);
    }
    dsched_sleep_until_us(100);
    if (d_obj == 0) {
        (void)dsched_mutex_unlock(&dm);
    } else if (d_obj == 1) {
        (void)dsched_sem_give(&dse, NULL);
    } else {
        uint32_t v = 1;
        (void)dsched_queue_send(&dq, &v, false, 0, NULL);
    }
    if (d_gap != 0) {
        sim_work((uint64_t)d_gap);
    }
    if (dsched_task_delete(dv) == 0) {
        d_del = 1;
    }
    FOREVER_SLEEP
}

/* What the core promises: a result that a waker handed to a waiter, which has not taken it, goes back when a delete claims the waiter, and
 * a claimed task takes nothing. It promises nothing for a result the victim had taken. The check therefore asks the delete itself,
 * inside its locked section (`dsched_check_delete_begun`), whether the victim still waited for its result; only that case counts. The original fault (a claimed victim that goes on and takes the result,
 * leaving it with a dead owner) still shows: on the core before the fix this reports 3, 3 and 3 of 400 seeds at cost 0 and 47
 * (mutex) at cost 1 on 2 cores. */
static void test_a_result_given_back_by_a_delete_from_the_other_core_is_not_taken_again_by_the_victim(void)
{
    static const char *const nm[] = { "mutex", "semaphore", "queue" };
    for (uint32_t cost = 0; cost < 2; cost++) {
        for (d_obj = 0; d_obj < 3; d_obj++) {
            unsigned lost = 0;
            uint32_t first = 0;
            for (uint32_t s = 1; s <= 800; s++) {
                begin_rand(s, cost, NULL);
                d_gap = cost != 0 ? (int)(s % 4) : 0;
                d_got = d_del = d_past = 0;
                dsched_mutex_init(&dm, false);
                dsched_sem_init(&dse, 1, 0);
                dsched_queue_init(&dq, dqb, 4, 2);
                sim_spawn("K", d_killer, NULL, 5, DSCHED_FIFO, 0);
                dv = sim_spawn("V", d_victim, NULL, 5, DSCHED_FIFO, 1);
                sim_run_until(2000);
                bool gone = d_del != 0 && d_got == 0 && !d_past &&
                            (d_obj == 0 ? dm.depth != 0 : d_obj == 1 ? dse.count == 0 : dq.count == 0);
                if (gone) {
                    lost++;
                    first = first != 0 ? first : s;
                }
            }
            CHECK_INT(lost, 0);
            if (lost != 0) {
                fprintf(stderr, "  %s, kernel cost %u us: the result went with the deleted waiter in %u of 800 seeds (first %u)\n",
                        nm[d_obj], (unsigned)cost, lost, (unsigned)first);
            }
        }
    }
}

/* ---- Suspend of a task that is resumed before its core takes the interrupt returns ---- */

static dsched_task_t *ev_v;
static uint64_t       ev_ret;

static void ev_victim(void *a)
{
    (void)a;
    for (;;) {
        dsched_irq_t s = dsched_port_irq_off();
        sim_work(200);
        dsched_port_irq_restore(s);
        sim_work(50);
    }
}
static void ev_stopper(void *a)
{
    (void)a;
    dsched_sleep_until_us(1000);
    (void)dsched_task_suspend(ev_v);
    ev_ret = sim_now();
    FOREVER_SLEEP
}
static void ev_resumer(void *a)
{
    (void)a;
    dsched_sleep_until_us(1010);
    dsched_task_resume(ev_v);
}

static void test_a_suspend_of_a_task_resumed_before_its_core_takes_the_interrupt_returns(void)
{
    unsigned hang = 0;
    for (uint32_t s = 1; s <= 40; s++) {
        begin_rand(s, 1, NULL);
        ev_ret = 0;
        ev_v = sim_spawn("V", ev_victim, NULL, 5, DSCHED_FIFO, 1);
        sim_spawn("S", ev_stopper, NULL, 5, DSCHED_FIFO, 0);
        sim_spawn("R", ev_resumer, NULL, 9, DSCHED_FIFO, 0);
        sim_run_until(20000);
        hang += ev_ret == 0u;
    }
    CHECK_INT(hang, 0);
    if (hang != 0) {
        fprintf(stderr, "  the suspend, called at 1 ms, had not returned at 20 ms in %u of 40 seeds\n", hang);
    }
}

/* ---- Two tasks that delete each other are both handed back ---- */

static dsched_task_t *md[2];
static int            md_freed, md_a, md_b;

static void md_dead(dsched_task_t *t)
{
    (void)t;
    md_freed++;
}
static void md_ta(void *a) { (void)a; dsched_sleep_us(100); md_a = 1; (void)dsched_task_delete(md[1]); md_a = 2; FOREVER_SLEEP }
static void md_tb(void *a) { (void)a; dsched_sleep_us(100); md_b = 1; (void)dsched_task_delete(md[0]); md_b = 2; FOREVER_SLEEP }

static void test_two_tasks_deleting_each_other_leave_neither_in_no_list(void)
{
    static const dsched_hooks_t hk = { .task_dead = md_dead };
    unsigned stuck = 0;
    for (uint32_t s = 1; s <= 400; s++) {
        begin_rand(s, s & 1u, &hk);
        s2_service();
        md_a = md_b = md_freed = 0;
        md[0] = sim_spawn("A", md_ta, NULL, 5, DSCHED_FIFO, 0);
        md[1] = sim_spawn("B", md_tb, NULL, 5, DSCHED_FIFO, 1);
        sim_run_until(100000);
        stuck += md_a == 1 && md_b == 1;
    }
    CHECK_INT(stuck, 0);
    if (stuck != 0) {
        fprintf(stderr, "  neither delete returned and neither task came back in %u of 400 seeds\n", stuck);
    }
}
#endif

/* ---- Two tasks that suspend each other are both resumed ---- */

#if DSCHED_SIM_CORES > 1
static dsched_task_t *ms[2];
static int            ms_a, ms_b;

static void ms_ta(void *a) { (void)a; dsched_sleep_us(100); ms_a = 1; (void)dsched_task_suspend(ms[1]); ms_a = 2; FOREVER_SLEEP }
static void ms_tb(void *a) { (void)a; dsched_sleep_us(100); ms_b = 1; (void)dsched_task_suspend(ms[0]); ms_b = 2; FOREVER_SLEEP }
static void ms_free(void *a)
{
    (void)a;
    dsched_sleep_us(5000);
    dsched_task_resume(ms[0]);
    dsched_task_resume(ms[1]);
}

static void test_two_tasks_suspending_each_other_both_come_back_when_resumed(void)
{
    unsigned stuck = 0;
    for (uint32_t s = 1; s <= 400; s++) {
        begin_rand(s, s & 1u, NULL);
        ms_a = ms_b = 0;
        ms[0] = sim_spawn("A", ms_ta, NULL, 5, DSCHED_FIFO, 0);
        ms[1] = sim_spawn("B", ms_tb, NULL, 5, DSCHED_FIFO, 1);
        sim_spawn("R", ms_free, NULL, 9, DSCHED_FIFO, 0);
        sim_run_until(100000);
        stuck += ms_a != 2 || ms_b != 2;
    }
    CHECK_INT(stuck, 0);
    if (stuck != 0) {
        fprintf(stderr, "  a suspend of the other task did not return, or the task did not come back, in %u of 400 seeds\n", stuck);
    }
}
#endif

/* ---- An event group wakes its waiters a batch at a time ---- */

#if DSCHED_SIM_CORES > 1
#define EB_N 20u
static dsched_evgrp_t eb_g;
static unsigned long  eb_sections;
static unsigned       eb_seen;
static bool           eb_done;

static int eb_prefer_core1(unsigned n, const sim_action_t *a, void *u)
{
    (void)u;
    for (unsigned i = 0; i < n; i++) {
        if (a[i].core == 1u) {
            return (int)i;
        }
    }
    return 0;
}

static void eb_waiter(void *a) { (void)a; (void)dsched_evgrp_wait(&eb_g, 1u, true, false, DSCHED_FOREVER, NULL); FOREVER_SLEEP }
static void eb_setter(void *a)
{
    (void)a;
    dsched_sleep_us(200);
    unsigned long before = sim_core_lock_takes();
    (void)dsched_evgrp_set(&eb_g, 1u, NULL);
    eb_sections = sim_core_lock_takes() - before;
    eb_done = true;
    FOREVER_SLEEP
}
static void eb_poll(void *a)
{
    (void)a;
    for (;;) {
        if (dsched_evgrp_get(&eb_g) != 0u) {
            eb_seen++;
        }
        sim_work(1);
    }
}

static void test_an_event_group_wakes_one_waiter_in_each_hold_and_clears_its_bits_before_the_first_wake(void)
{
    sim_cfg_t k;
    memset(&k, 0, sizeof k);
    k.chooser = eb_prefer_core1;
    k.kernel_cost_us = 1;
    sim_reset(&k);
    dsched_evgrp_init(&eb_g);
    eb_sections = 0;
    eb_seen = 0;
    eb_done = false;
    for (unsigned i = 0; i < EB_N; i++) {
        CHECK(sim_spawn("w", eb_waiter, NULL, 5, DSCHED_FIFO, 0) != NULL);
    }
    CHECK(sim_spawn("set", eb_setter, NULL, 9, DSCHED_FIFO, 0) != NULL);
    CHECK(sim_spawn("poll", eb_poll, NULL, 5, DSCHED_FIFO, 1) != NULL);
    sim_run_until(5000);
    CHECK(eb_done);
    /* One wake in each hold: the scan takes the lock and every one of the waiters takes it again, by this core alone. A set that
     * wakes several in a hold, or all of them, takes it fewer times and keeps the other cores out for as long. */
    CHECK(eb_sections >= (unsigned long)EB_N);
    if (eb_sections < (unsigned long)EB_N) {
        fprintf(stderr, "  the set of %u waiters took the lock %lu times\n", (unsigned)EB_N, eb_sections);
    }
    /* The bits the waiters clear are cleared in the hold that set them: nobody sees them between two batches. */
    CHECK_INT(eb_seen, 0);
    if (eb_seen != 0u) {
        fprintf(stderr, "  the other core saw the bit of an event group that clears it %u times\n", eb_seen);
    }
}
#endif

/* ---- The stack-overflow hook runs with the scheduler lock open ---- */

#if DSCHED_SIM_CORES > 1
static int  sh_locked, sh_n;

static bool sh_hook(dsched_task_t *t)
{
    (void)t;
    sh_n++;
    sh_locked += sim_lock_held() ? 1 : 0;
    return true;
}
static void sh_run(void *a) { (void)a; for (;;) { sim_work(100); } }
static void sh_fault(void *a)
{
    (void)a;
    dsched_stack_fault();
    dsched_port_switch_request();
}

static void test_the_stack_overflow_hook_is_called_with_the_scheduler_lock_open(void)
{
    static const dsched_hooks_t hk = { .stack_overflow = sh_hook };
    sh_locked = sh_n = 0;
    sim_begin(1, &hk);
    s2_service();
    CHECK(sim_spawn("v", sh_run, NULL, 5, DSCHED_FIFO, 0) != NULL);
    sim_at(500, 0, sh_fault, NULL);
    sim_run_until(2000);
    CHECK_INT(sh_n, 1);
    CHECK_INT(sh_locked, 0);
}
#endif

/* ---- A task deleted while it enters an event-group wait does not park ---- */

#if DSCHED_SIM_CORES > 1
static dsched_evgrp_t ew_g;
static dsched_task_t *ew_v;
static int            ew_gap;

static void ew_victim(void *a)
{
    (void)a;
    for (;;) {
        (void)dsched_evgrp_wait(&ew_g, 1u, false, false, 30, NULL);
    }
}
static void ew_killer(void *a)
{
    (void)a;
    sim_work((uint64_t)ew_gap);
    (void)dsched_task_delete(ew_v);
}

static void test_a_task_deleted_while_it_enters_an_event_group_wait_does_not_park_in_it(void)
{
    unsigned bad = 0;
    for (uint32_t s = 1; s <= 400; s++) {
        begin_rand(s, s & 1u, NULL);
        s2_service();
        dsched_evgrp_init(&ew_g);
        ew_gap = 5 + (int)(s % 90u);
        ew_v = sim_spawn("V", ew_victim, NULL, 5, DSCHED_FIFO, 1);
        sim_spawn("K", ew_killer, NULL, 6, DSCHED_FIFO, 0);
        sim_run_until(3000);
        bad += sim_violation() != NULL || !dsched_waitq_empty(&ew_g.wq);
    }
    CHECK_INT(bad, 0);
    if (bad != 0) {
        fprintf(stderr, "  a deleted task was left in the wait list of an event group, or an invariant failed, in %u of 400 seeds\n", bad);
    }
}
#endif

/* ---- A task suspended while it enters an event-group wait stays suspended ---- */

#if DSCHED_SIM_CORES > 1
static unsigned ep_n, ep_at_stop, ep_later;
static int      ep_gap;

static void ep_victim(void *a)
{
    (void)a;
    for (;;) {
        (void)dsched_evgrp_wait(&ew_g, 1u, false, false, 30, NULL);
        ep_n++;
    }
}
static void ep_stopper(void *a)
{
    (void)a;
    sim_work((uint64_t)ep_gap);
    if (dsched_task_suspend(ew_v) == 0) {
        ep_at_stop = ep_n;
        dsched_sleep_us(2000);
        ep_later = ep_n;
        dsched_task_resume(ew_v);
    }
}

static void test_a_task_suspended_while_it_enters_an_event_group_wait_stays_suspended(void)
{
    unsigned moved = 0;
    for (uint32_t s = 1; s <= 400; s++) {
        begin_rand(s, s & 1u, NULL);
        dsched_evgrp_init(&ew_g);
        ep_n = ep_at_stop = ep_later = 0;
        ep_gap = 5 + (int)(s % 90u);
        ew_v = sim_spawn("V", ep_victim, NULL, 5, DSCHED_FIFO, 1);
        sim_spawn("S", ep_stopper, NULL, 6, DSCHED_FIFO, 0);
        sim_run_until(5000);
        moved += ep_later != ep_at_stop;
    }
    CHECK_INT(moved, 0);
    if (moved != 0) {
        fprintf(stderr, "  a suspended task went on timing out of an event-group wait in %u of 400 seeds\n", moved);
    }
}
#endif

/* ---- The "any" tasks of a queue on 3 and more cores ---- */

#if DSCHED_SIM_CORES == 4
static uint64_t an_at[4];

static void an_hog(void *a) { (void)a; for (;;) { sim_work(100); } }
static void an_burst(void *a) { sim_work(50); an_at[(uintptr_t)a] = sim_now(); }
static void an_make(void *a)
{
    (void)a;
    dsched_task_cfg_t c = cfg_of("p1", an_burst, (void *)1, 5, DSCHED_FIFO, 3);
    dsched_sleep_us(100);
    c.allowed = (uint8_t)((1u << 3) | (1u << 1));
    (void)sim_spawn_cfg(&c);
    c = cfg_of("p2", an_burst, (void *)2, 5, DSCHED_FIFO, 3);
    c.allowed = (uint8_t)((1u << 3) | (1u << 2));
    (void)sim_spawn_cfg(&c);
}

static void test_a_second_any_task_allowed_on_an_idle_core_is_offered_when_the_first_is_not(void)
{
    sim_begin(1, NULL);
    memset(an_at, 0, sizeof an_at);
    (void)sim_spawn("H3", an_hog, NULL, 9, DSCHED_FIFO, 3);
    (void)sim_spawn("H1", an_hog, NULL, 9, DSCHED_FIFO, 1);
    (void)sim_spawn("mk", an_make, NULL, 20, DSCHED_FIFO, 0);
    sim_run_until(1000000);
    CHECK(sim_violation() == NULL);
    CHECK(an_at[2] != 0u && an_at[2] <= 2000u);
    if (an_at[2] == 0u || an_at[2] > 2000u) {
        fprintf(stderr, "  p2, allowed on cores 2 and 3, ran at %llu us with core 2 idle all along (violation %s)\n",
                (unsigned long long)an_at[2], sim_violation() != NULL ? sim_violation() : "-");
    }
}

static dsched_task_t *aw_v;
static dsched_sem_t   aw_g;
static uint64_t       aw_ran;

static void aw_victim(void *a)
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
static void aw_stopper(void *a) { (void)a; dsched_sleep_until_us(1100); (void)dsched_task_suspend(aw_v); FOREVER_SLEEP }
static void aw_give(void *a) { (void)a; (void)dsched_sem_give(&aw_g, NULL); }
static void aw_any(void *a) { (void)a; (void)dsched_sem_take(&aw_g, DSCHED_FOREVER); aw_ran = sim_now(); FOREVER_SLEEP }
static void aw_resumer(void *a) { (void)a; dsched_sleep_until_us(1150); dsched_task_resume(aw_v); for (;;) { sim_work(1000); } }

static void test_an_any_task_woken_while_the_task_of_its_home_core_is_stopped_then_resumed_is_offered(void)
{
    unsigned bad = 0;
    for (uint32_t s = 1; s <= 40; s++) {
        begin_rand(s, 1, NULL);
        aw_ran = 0;
        dsched_sem_init(&aw_g, 1, 0);
        aw_v = sim_spawn("V", aw_victim, NULL, 9, DSCHED_FIFO, 3);
        sim_spawn("S", aw_stopper, NULL, 5, DSCHED_FIFO, 0);
        sim_spawn("R", aw_resumer, NULL, 9, DSCHED_FIFO, 1);
        sim_spawn("P", aw_any, NULL, 5, DSCHED_FIFO, -1);
        sim_at(1130, 0, aw_give, NULL);
        sim_run_until(50000);
        bad += aw_ran == 0u;
    }
    CHECK_INT(bad, 0);
    if (bad != 0) {
        fprintf(stderr, "  the any task, woken while its home core's task was stopped, had not run by 50 ms in %u of 40 seeds, core 2 idle\n", bad);
    }
}
#endif

/* ---- Two gives on a binary semaphore: the second says whether it kept its token ---- */

static dsched_sem_t bg_s;
static int          bg_took, bg_r1, bg_r2;
static dsched_task_t *bg_w;

static void bg_waiter(void *a) { (void)a; for (;;) { if (dsched_sem_take(&bg_s, DSCHED_FOREVER) == 0) { bg_took++; } } }
static void bg_ctl(void *a)
{
    (void)a;
    dsched_sleep_us(100);
    bg_r1 = dsched_sem_give(&bg_s, NULL);
    bg_r2 = dsched_sem_give(&bg_s, NULL);
    (void)dsched_task_suspend(bg_w);
    dsched_task_resume(bg_w);
    dsched_sleep_us(100000);
}

static void test_a_second_give_on_a_binary_semaphore_that_returned_zero_gave_a_token_that_is_taken(void)
{
    s2_begin(1);
    dsched_sem_init(&bg_s, 1, 0);
    bg_took = 0;
    bg_w = sim_spawn("w", bg_waiter, NULL, 5, DSCHED_FIFO, 0);
    sim_spawn("c", bg_ctl, NULL, 9, DSCHED_FIFO, 0);
    sim_run_until(50000);
    CHECK(bg_r1 == 0);
    CHECK(bg_r2 != 0 || bg_took == 2);
    if (bg_r2 == 0 && bg_took != 2) {
        fprintf(stderr, "  two gives returned 0 and %d, but %d took(s) followed\n", bg_r2, bg_took);
    }
}

/* ---- The wake of a stopped queue receiver goes on to the next one ---- */

static dsched_queue_t qr_q;
static uint32_t       qr_b[4];
static dsched_task_t *qr_a;
static uint64_t       qr_got_b;

static void qr_ra(void *a) { (void)a; uint32_t v; (void)dsched_queue_receive(&qr_q, &v, DSCHED_FOREVER); FOREVER_SLEEP }
static void qr_rb(void *a) { (void)a; uint32_t v; (void)dsched_queue_receive(&qr_q, &v, DSCHED_FOREVER); qr_got_b = sim_now(); FOREVER_SLEEP }
static void qr_ctl(void *a)
{
    (void)a;
    uint32_t v = 1;
    dsched_sleep_us(100);
    (void)dsched_queue_send(&qr_q, &v, false, 0, NULL);
    (void)dsched_task_suspend(qr_a);
    FOREVER_SLEEP
}

static void test_the_item_sent_to_a_receiver_that_is_stopped_before_it_runs_reaches_the_next_receiver(void)
{
    sim_begin(1, NULL);
    qr_got_b = 0;
    dsched_queue_init(&qr_q, qr_b, 4, 4);
    qr_a = sim_spawn("a", qr_ra, NULL, 6, DSCHED_FIFO, 0);
    sim_spawn("b", qr_rb, NULL, 5, DSCHED_FIFO, 0);
    sim_spawn("c", qr_ctl, NULL, 9, DSCHED_FIFO, 0);
    sim_run_until(5000);
    CHECK(qr_got_b != 0u);
    CHECK_INT(qr_q.count, 0);
}

/* ---- The wake of a stopped queue sender goes on to the next one ---- */

static dsched_queue_t qs_q;
static uint32_t       qs_b[1];
static dsched_task_t *qs_s1;
static uint64_t       qs_done2;

static void qs_send1(void *a) { (void)a; uint32_t v = 2; (void)dsched_queue_send(&qs_q, &v, false, DSCHED_FOREVER, NULL); FOREVER_SLEEP }
static void qs_send2(void *a) { (void)a; uint32_t v = 3; if (dsched_queue_send(&qs_q, &v, false, DSCHED_FOREVER, NULL) == 0) { qs_done2 = sim_now(); } FOREVER_SLEEP }
static void qs_ctl(void *a)
{
    (void)a;
    uint32_t v = 1;
    (void)dsched_queue_send(&qs_q, &v, false, 0, NULL);
    dsched_sleep_us(100);
    (void)dsched_queue_receive(&qs_q, &v, DSCHED_FOREVER);
    (void)dsched_task_suspend(qs_s1);
    FOREVER_SLEEP
}

static void test_a_slot_freed_for_a_sender_that_is_stopped_before_it_runs_reaches_the_next_sender(void)
{
    sim_begin(1, NULL);
    qs_done2 = 0;
    dsched_queue_init(&qs_q, qs_b, 4, 1);
    qs_s1 = sim_spawn("s1", qs_send1, NULL, 6, DSCHED_FIFO, 0);
    sim_spawn("s2", qs_send2, NULL, 5, DSCHED_FIFO, 0);
    sim_spawn("c", qs_ctl, NULL, 9, DSCHED_FIFO, 0);
    sim_run_until(5000);
    CHECK(qs_done2 != 0u);
}

/* ---- The slice of a round-robin task that blocked starts whole ---- */

static uint64_t sb_y_first;

static void sb_x(void *a)
{
    (void)a;
    sim_work(9000);
    dsched_sleep_us(100);
    for (;;) {
        sim_work(100);
    }
}
static void sb_y(void *a)
{
    (void)a;
    for (;;) {
        sim_work(100);
        if (sb_y_first == 0u) {
            sb_y_first = sim_now();
        }
    }
}

static uint64_t sb_x_ran_after;
static dsched_task_t *sb_xt;

static void test_a_round_robin_task_that_blocked_starts_its_next_slice_whole(void)
{
    sim_begin(1, NULL);
    sb_y_first = 0;
    sb_xt = sim_spawn("x", sb_x, NULL, 5, DSCHED_RR, 0);
    sim_spawn("y", sb_y, NULL, 5, DSCHED_RR, 0);
    sim_run_until(9100u + 2u * DSCHED_SLICE_US);
    /* x ran 9 ms, slept 100 us and came back behind y; y has had a whole slice and x gets a whole one too. */
    uint64_t cx = dsched_task_consumed_us(sb_xt);
    CHECK(cx >= 9000u + DSCHED_SLICE_US - 1500u);
    if (cx < 9000u + DSCHED_SLICE_US - 1500u) {
        fprintf(stderr, "  x consumed %llu us: its slice after the block was cut short\n", (unsigned long long)cx);
    }
    (void)sb_x_ran_after;
}

/* ---- A slice a task kept when its peer left is dropped when it blocks ---- */

static dsched_task_t *r5_sy;
static uint64_t r5_sy_gap;

static void r5_sx(void *a)
{
    (void)a;
    dsched_sleep_until_us(20);
    sim_work(7900);
    (void)dsched_task_suspend(r5_sy);
    sim_work(300);
    dsched_sleep_us(1000);
    for (;;) {
        sim_work(100);
    }
}
static void r5_sy_body(void *a)
{
    (void)a;
    uint64_t prev = 0;
    dsched_sleep_until_us(20);
    for (;;) {
        sim_work(100);
        uint64_t now = sim_now();
        if (prev != 0u && now - prev > 1000u && prev > 8500u && r5_sy_gap == 0u) {
            r5_sy_gap = now - prev;
        }
        prev = now;
    }
}
static void r5_sl(void *a) { (void)a; dsched_sleep_until_us(8050); for (;;) { dsched_sleep_us(1000000); } }
static void r5_sp(void *a)
{
    (void)a;
    dsched_sleep_until_us(8500);
    dsched_task_resume(r5_sy);
    FOREVER_SLEEP
}

static void test_a_slice_kept_when_the_peer_left_is_dropped_when_the_task_blocks(void)
{
    /* x suspends its peer y itself, so the slice it had armed ends with what is left of it; a task of a lower level wakes and sleeps
     * again, which makes the core look at the slice; x blocks, y comes back and x wakes behind it. x's next slice is a whole one
     * (about 10 ms), not the 2 ms that were left. */
    sim_begin(1, NULL);
    r5_sy_gap = 0;
    (void)sim_spawn("x", r5_sx, NULL, 5, DSCHED_RR, 0);
    r5_sy = sim_spawn("y", r5_sy_body, NULL, 5, DSCHED_RR, 0);
    (void)sim_spawn("l", r5_sl, NULL, 2, DSCHED_FIFO, 0);
    (void)sim_spawn("p", r5_sp, NULL, 9, DSCHED_FIFO, 0);
    sim_run_until(60000);
    CHECK(sim_violation() == NULL);
    CHECK(r5_sy_gap >= 9500u);
}

/* ---- The windows of a hard task stay on the grid of its period when the tick that ends one is late ---- */

static dsched_task_t *wg_h;

static void wg_z(void *a)
{
    (void)a;
    dsched_sleep_until_us(950);
    dsched_irq_t m = dsched_port_irq_off();
    sim_work(150);
    dsched_port_irq_restore(m);
}

static void test_a_hard_task_keeps_the_grid_of_its_windows_when_the_tick_that_ends_one_is_late(void)
{
    sim_begin(1, NULL);
    dsched_task_cfg_t c = cfg_of("h", spin_main, NULL, 70, DSCHED_FIFO, 0);
    c.budget_us = 400;
    c.period_us = 1000;
    wg_h = sim_spawn_cfg(&c);
    CHECK(sim_spawn("z", wg_z, NULL, 30, DSCHED_FIFO, 0) != NULL);
    sim_spawn("o", spin_main, NULL, DSCHED_LEVEL_ORDINARY, DSCHED_ORDINARY, 0);
    sim_run_until(20250);
    uint64_t used = dsched_task_consumed_us(wg_h);
    /* Twenty windows of 400 us on the grid, then 250 us into the twenty-first, which starts at 20 ms; counted from the one late
     * tick, every window after it starts 100 us late and the twenty-first has not begun. */
    CHECK(used >= 8200u);
    if (used < 8200u) {
        fprintf(stderr, "  the hard task ran %llu us of 20.25 ms, 8250 expected: its windows left the grid\n", (unsigned long long)used);
    }
}

/* ---- A budget found spent at a switch-out leaves the task one microsecond, not a new window ---- */

#if DSCHED_SIM_CORES > 1
static dsched_task_t *bo_h;
static uint32_t       bo_left;
static uint32_t       bo_left_demoted;

/* The switch-out of a hard task whose budget is spent and whose window has not ended: the class leaves it one microsecond, so that the
 * tick demotes it; a whole new budget would let it run a second time in the window. The switch-out is called as the core's switch calls
 * it, from an interrupt, with the task current. */
static void bo_probe(void *a)
{
    (void)a;
    dsched_irq_t s = dsched_lock();
    bo_h->cls.left_us = 0u;
    dsched_class_switch_out_locked(0, bo_h, sim_now());
    bo_left = bo_h->cls.left_us;
    bo_left_demoted = (bo_h->cls.flags & DSCHED_CF_DEMOTED) != 0u;
    bo_h->cls.left_us = 50u;
    dsched_unlock(s);
}

static void test_a_budget_spent_when_the_task_is_switched_out_is_not_given_again_at_once(void)
{
    sim_begin(1, NULL);
    dsched_task_cfg_t c = cfg_of("h", spin_main, NULL, 70, DSCHED_FIFO, 0);
    c.budget_us = 100;
    c.period_us = 10000;
    bo_h = sim_spawn_cfg(&c);
    sim_at(5, 0, bo_probe, NULL);
    sim_run_until(6);
    CHECK_INT(bo_left, 1);
    CHECK_INT(bo_left_demoted, 0);
}
#endif

/* ---- A hard task switched in after its window ended gets the next window ---- */

#if DSCHED_SIM_CORES > 1
static uint32_t wi_left;

static void wi_probe(void *a)
{
    (void)a;
    dsched_irq_t s = dsched_lock();
    bo_h->cls.left_us = 1u;
    dsched_class_switch_in_locked(0, bo_h, sim_now() + 5000u);
    wi_left = bo_h->cls.left_us;
    bo_h->cls.left_us = 50u;
    dsched_unlock(s);
}

static void test_a_hard_task_switched_in_after_its_window_ended_gets_the_next_window(void)
{
    sim_begin(1, NULL);
    dsched_task_cfg_t c = cfg_of("h", spin_main, NULL, 70, DSCHED_FIFO, 0);
    c.budget_us = 100;
    c.period_us = 1000;
    bo_h = sim_spawn_cfg(&c);
    sim_at(5, 0, wi_probe, NULL);
    sim_run_until(6);
    CHECK_INT(wi_left, 100);
}
#endif

/* ---- A task woken before its core switches goes behind the equals it left ---- */

#if DSCHED_SIM_CORES > 1
static uint64_t wq_order[4];
static unsigned wq_n;
static dsched_sem_t wq_s;

static void wq_w(void *a) { (void)a; sim_work(50); (void)dsched_sem_take(&wq_s, DSCHED_FOREVER); if (wq_n < 4u) { wq_order[wq_n++] = 1u; } for (;;) { sim_work(100); if (wq_n < 4u) { wq_order[wq_n++] = 1u; } } }
static void wq_e(void *a) { (void)a; for (;;) { sim_work(100); if (wq_n < 4u) { wq_order[wq_n++] = 2u; } } }
static void wq_give(void *a) { (void)a; (void)dsched_sem_give(&wq_s, NULL); }

static void test_a_task_woken_while_it_is_still_on_its_core_goes_behind_its_equal(void)
{
    /* The give lands between w's call to block and its switch away: w is READY again while still current, and the promise is that it
     * goes behind the equal it left, so e runs first. That window is narrow and the runs are repeatable, so these are seeds found
     * to fall in it, on 2 and on 4 cores, with the one mutation that breaks the promise sending w first in every one of them. */
    static const uint32_t seeds[] = { 93u, 207u, 270u, 286u };
    for (unsigned i = 0; i < sizeof seeds / sizeof seeds[0]; i++) {
        uint32_t s = seeds[i];
        begin_rand(s, 1, NULL);
        wq_n = 0;
        memset(wq_order, 0, sizeof wq_order);
        dsched_sem_init(&wq_s, 2, 0);
        /* Both may run on core 0 only, so that no idle core takes the equal: the equal is always behind w on that core. */
        dsched_task_cfg_t cw = cfg_of("w", wq_w, NULL, 5, DSCHED_RR, 0), ce = cfg_of("e", wq_e, NULL, 5, DSCHED_RR, 0);
        cw.allowed = ce.allowed = 1u;
        (void)sim_spawn_cfg(&cw);
        (void)sim_spawn_cfg(&ce);
        sim_at(40u + s % 16u, 1, wq_give, NULL);
        sim_run_until(3000);
        CHECK_INT((int)wq_order[0], 2);
        if (wq_order[0] != 2u) {
            fprintf(stderr, "  seed %u: the task woken while still on its core ran before the equal it left\n", (unsigned)s);
        }
    }
}
#endif

#if DSCHED_SIM_CORES > 1
/* ---- An ordinary task that an idle core stole is charged for the time it runs there ---- */

static uint64_t st_used[3];
static dsched_task_t *st_t[3];

static void st_hog(void *a) { unsigned i = (unsigned)(uintptr_t)a; for (;;) { sim_work(1000); st_used[i] += 1000; if (i != 0u) { dsched_sleep_us(10); } } }

static void test_an_ordinary_task_stolen_by_an_idle_core_is_charged_for_the_time_it_runs_there(void)
{
    sim_begin(1, NULL);
    memset(st_used, 0, sizeof st_used);
    sim_spawn("H", st_hog, (void *)0, 6, DSCHED_FIFO, 0);
    for (uintptr_t i = 1; i <= 2; i++) {
        dsched_task_cfg_t c = cfg_of("o", st_hog, (void *)i, DSCHED_LEVEL_ORDINARY, DSCHED_ORDINARY, 0);
        c.allowed = (uint8_t)((1u << NC) - 1u);
        st_t[i] = sim_spawn_cfg(&c);
    }
    sim_run_until(100000);
    /* Whichever one the idle core took ran there for 100 ms: its virtual time moved with its consumed time (nice 0: one for one). */
    uint64_t moved = st_t[1]->cls.vtime > st_t[2]->cls.vtime ? st_t[1]->cls.vtime : st_t[2]->cls.vtime;
    uint64_t ran = st_used[1] > st_used[2] ? st_used[1] : st_used[2];
    CHECK(ran >= 50000u);
    CHECK(moved + 5000u >= ran);
    if (moved + 5000u < ran) {
        fprintf(stderr, "  a task ran %llu us on the thief but its virtual time is %llu\n", (unsigned long long)ran, (unsigned long long)moved);
    }
}
#endif

/* ---- Timers that expire together do not hold the lock together ---- */

#if DSCHED_SIM_CORES > 1
#define TX_N 24u
static dsched_timer_t tx_t[TX_N];
static unsigned long  tx_before, tx_after;
static unsigned       tx_started;

static void tx_cb(void *a) { (void)a; }
static void tx_mark_before(void *a) { (void)a; tx_before = sim_lock_epoch(); }
static void tx_mark_after(void *a) { (void)a; tx_after = sim_lock_epoch(); }
static void tx_start(void *a)
{
    (void)a;
    for (unsigned i = 0; i < tx_started; i++) {
        (void)dsched_timer_start(&tx_t[i], 1000, 0);
    }
    FOREVER_SLEEP
}

/* The locked sections entered between 990 and 1200 us, while `n` timers expire at 1000. */
static unsigned long tx_sections(unsigned n)
{
    s2_begin(1);
    tx_started = n;
    for (unsigned i = 0; i < TX_N; i++) {
        dsched_timer_init(&tx_t[i], tx_cb, NULL);
    }
    CHECK(sim_spawn("st", tx_start, NULL, 5, DSCHED_FIFO, 0) != NULL);
    sim_at(990, 0, tx_mark_before, NULL);
    sim_at(1200, 0, tx_mark_after, NULL);
    sim_run_until(2000);
    return tx_after - tx_before;
}

static void test_a_give_from_the_other_core_is_not_held_up_by_every_timer_that_expires_together(void)
{
    unsigned long one = tx_sections(1), many = tx_sections(TX_N);
    /* Every further timer costs the expiry's own locked section (R5: the lock is released between two expiries) and the sections of
     * its callback and the service: 3 each. Under one hold for all the expiries a timer costs 2. */
    CHECK(many >= one + 3u * (TX_N - 1u) - 8u);
    if (many < one + 3u * (TX_N - 1u) - 8u) {
        fprintf(stderr, "  %u timers expired together in %lu locked sections, one timer in %lu: the expiries shared one hold of the lock\n",
                TX_N, many, one);
    }
}
#endif


/* ================================================ Fourth review: faults that no suite killed ================================================ */

#if DSCHED_SIM_CORES > 1
/* ---- A task deleted while it deletes another does not leave its victim a zombie for good ---- */

static dsched_task_t *r4_b, *r4_a;
static int r4_ret;

static void r4_victim(void *a)
{
    (void)a;
    for (;;) {
        dsched_irq_t s = dsched_port_irq_off();
        sim_work(30);
        dsched_port_irq_restore(s);
        sim_work(1);
    }
}
static void r4_deleter(void *a)
{
    (void)a;
    dsched_sleep_until_us(100);
    (void)dsched_task_delete(r4_b);
    r4_ret = 1;
    FOREVER_SLEEP
}
static void r4_killer(void *a)
{
    dsched_sleep_until_us(100u + (uint64_t)(uintptr_t)a);
    (void)dsched_task_delete(r4_a);
    FOREVER_SLEEP
}

static void test_a_victim_whose_deleter_is_deleted_in_the_middle_is_not_left_a_zombie_for_good(void)
{
    /* Delete and suspend wait for the victim's core with this core's interrupts off: with them on, the waiting core takes the interrupt
     * that deletes the waiter, leaves the claim of the victim behind, and nobody reaps it (1262 of 2000 seeds without it). */
    unsigned orphans = 0;
    for (uint32_t s = 1; s <= 300; s++) {
        begin_rand(s, 1, NULL);
        r4_ret = 0;
        r4_b = sim_spawn("B", r4_victim, NULL, 4, DSCHED_FIFO, 1);
        r4_a = sim_spawn("A", r4_deleter, NULL, 5, DSCHED_FIFO, 0);
        (void)sim_spawn("K", r4_killer, (void *)(uintptr_t)(s % 40u), 9, DSCHED_FIFO, 0);
        sim_run_until(5000);
        orphans += r4_b->state == DSCHED_ST_ZOMBIE ? 1u : 0u;
    }
    CHECK_INT(orphans, 0);
}

/* ---- A set of an event group is not interrupted between two wakes ---- */

static dsched_evgrp_t r4_eg;
static int r4_woke;

static void r4_ew(void *a) { (void)a; (void)dsched_evgrp_wait(&r4_eg, 1u, false, false, DSCHED_FOREVER, NULL); r4_woke++; FOREVER_SLEEP }
static void r4_es(void *a) { (void)a; dsched_sleep_until_us(100); (void)dsched_evgrp_set(&r4_eg, 1u, NULL); FOREVER_SLEEP }
static void r4_ek(void *a)
{
    dsched_sleep_until_us(100u + (uint64_t)(uintptr_t)a);
    (void)dsched_task_delete(r4_a);
    FOREVER_SLEEP
}

static void test_a_setter_deleted_in_the_middle_of_a_set_leaves_no_waiter_asleep(void)
{
    /* The set keeps this core's interrupts off between its wakes, so the delete that lands on its core waits for the set to end. With
     * the interrupts open between two wakes the setter is deleted with waiters still on its stack and they sleep for good. */
    unsigned lost = 0;
    for (uint32_t s = 1; s <= 300; s++) {
        begin_rand(s, 1, NULL);
        dsched_evgrp_init(&r4_eg);
        r4_woke = 0;
        for (int i = 0; i < 8; i++) {
            (void)sim_spawn("w", r4_ew, NULL, 4, DSCHED_FIFO, 0);
        }
        r4_a = sim_spawn("S", r4_es, NULL, 9, DSCHED_FIFO, 0);
        (void)sim_spawn("K", r4_ek, (void *)(uintptr_t)(s % 25u), 9, DSCHED_FIFO, 1);
        sim_run_until(5000);
        lost += (sim_violation() != NULL || (r4_eg.bits != 0u && r4_woke < 8)) ? 1u : 0u;
    }
    CHECK_INT(lost, 0);
}

/* ---- The task of the busy core's equal that was woken from there runs on the idle core ---- */

static uint64_t r4_used[4];
static dsched_sem_t r4_g;

static void r4_hog(void *a) { for (;;) { sim_work(100); r4_used[(uintptr_t)a] += 100; } }
static void r4_wait_hog(void *a) { (void)dsched_sem_take(&r4_g, DSCHED_FOREVER); r4_hog(a); }
static void r4_give(void *a) { (void)a; (void)dsched_sem_give(&r4_g, NULL); }

static void test_an_equal_woken_from_the_busy_home_core_shares_the_idle_core_with_the_stolen_task(void)
{
    sim_begin(1, NULL);
    memset(r4_used, 0, sizeof r4_used);
    dsched_sem_init(&r4_g, 1, 0);
    (void)sim_spawn("H", r4_hog, (void *)0, 9, DSCHED_RR, DSCHED_SIM_CORES - 1);
    (void)sim_spawn("a", r4_hog, (void *)1, 3, DSCHED_RR, -1);
    (void)sim_spawn("b", r4_wait_hog, (void *)2, 3, DSCHED_RR, -1);
    sim_at(20000, DSCHED_SIM_CORES - 1, r4_give, NULL);
    sim_run_until(1000000);
    CHECK(r4_used[1] > 100000u);
    CHECK(r4_used[2] > 100000u);
    if (r4_used[2] <= 100000u) {
        fprintf(stderr, "  the equal woken from the busy core got %llu us of 1 s\n", (unsigned long long)r4_used[2]);
    }
}

/* ---- The core of a stolen task that is itself the waker's core arms its slice for the equal it was woken for ---- */

static void test_an_equal_woken_by_an_interrupt_on_the_core_of_the_stolen_task_shares_that_core(void)
{
    sim_begin(1, NULL);
    memset(r4_used, 0, sizeof r4_used);
    dsched_sem_init(&r4_g, 1, 0);
    (void)sim_spawn("H", r4_hog, (void *)0, 9, DSCHED_RR, 0);
    dsched_task_cfg_t ca = cfg_of("a", r4_hog, (void *)1, 3, DSCHED_RR, 0);
    dsched_task_cfg_t cb = cfg_of("b", r4_wait_hog, (void *)2, 3, DSCHED_RR, 0);
    ca.allowed = cb.allowed = 3u;
    CHECK(sim_spawn_cfg(&ca) != NULL);
    CHECK(sim_spawn_cfg(&cb) != NULL);
    sim_at(20000, 1, r4_give, NULL);
    sim_run_until(1000000);
    CHECK(r4_used[1] > 100000u);
    CHECK(r4_used[2] > 100000u);
    if (r4_used[2] <= 100000u || r4_used[1] <= 100000u) {
        fprintf(stderr, "  the two equals on the one free core got %llu and %llu us of 1 s\n", (unsigned long long)r4_used[1], (unsigned long long)r4_used[2]);
    }
}

/* ---- A task that a stack fault ends leaves every list and every mutex it was in ---- */

static dsched_sem_t r4_s;
static dsched_mutex_t r4_m;
static dsched_task_t *r4_v;
static int r4_hooks, r4_dead, r4_wgot;
static dsched_task_t r4_v0;
static uint8_t r4_vs[SIM_STACK_BYTES] __attribute__((aligned(16)));

static bool r4_ovf(dsched_task_t *t) { (void)t; r4_hooks++; return true; }
static void r4_gone(dsched_task_t *t) { (void)t; r4_dead++; }
static void r4_sv(void *a) { (void)a; dsched_sleep_until_us(100); (void)dsched_sem_take(&r4_s, DSCHED_FOREVER); FOREVER_SLEEP }
static void r4_fault(void *a)
{
    (void)a;
    dsched_task_t *t = dsched_g.core[sim_core()].cur;
    if (t != r4_v || r4_hooks != 0 || r4_v->state == DSCHED_ST_ZOMBIE) {
        return;
    }
    dsched_stack_fault();
    dsched_port_switch_request();
}
static void r4_sgive(void *a) { (void)a; dsched_sleep_until_us(1000); (void)dsched_sem_give(&r4_s, NULL); FOREVER_SLEEP }
static void r4_sdel(void *a)
{
    dsched_sleep_until_us(100u + (uint64_t)(uintptr_t)a);
    if (dsched_task_delete(r4_v) == 0) {
        r4_dead += 100;
    }
    FOREVER_SLEEP
}

static void test_a_task_ended_by_a_stack_fault_is_in_no_wait_list_and_is_handed_back_once(void)
{
    static const dsched_hooks_t hk = { .stack_overflow = r4_ovf, .task_dead = r4_gone };
    unsigned in_list = 0, twice = 0, faults = 0;
    for (uint32_t k = 1; k <= 1500; k++) {
        sim_cfg_t c;
        memset(&c, 0, sizeof c);
        c.chooser = chr_;
        c.kernel_cost_us = 1u + k % 4u;
        c.hooks = &hk;
        rs = k * 7919u;
        r4_hooks = r4_dead = 0;
        sim_reset(&c);
        dsched_sem_init(&r4_s, 1, 0);
        s2_service();
        dsched_task_cfg_t q = cfg_of("V", r4_sv, NULL, 5, DSCHED_FIFO, 1);
        q.stack = r4_vs;
        q.stack_size = sizeof r4_vs;
        r4_v = &r4_v0;
        (void)dsched_task_init(r4_v, &q);
        (void)sim_spawn("G", r4_sgive, NULL, 5, DSCHED_FIFO, 0);
        if ((k & 1u) != 0u) {
            (void)sim_spawn("D", r4_sdel, (void *)(uintptr_t)(k % 37u), 6, DSCHED_FIFO, 0);
        }
        sim_at(100u + k % 23u, 1, r4_fault, NULL);
        sim_run_until(5000);
        faults += (unsigned)r4_hooks;
        if (sim_violation() != NULL || (r4_hooks != 0 && !dsched_waitq_empty(&r4_s.wq))) {
            in_list++;
        }
        if (r4_dead > 100 || r4_dead == 2) {
            twice++;
        }
    }
    CHECK(faults > 0u);
    CHECK_INT(in_list, 0);
    CHECK_INT(twice, 0);
}

static void r4_mv(void *a)
{
    (void)a;
    dsched_sleep_until_us(50);
    if (dsched_mutex_lock(&r4_m, DSCHED_FOREVER) == 0) {
        (void)dsched_mutex_unlock(&r4_m);
    }
    FOREVER_SLEEP
}
static void r4_mw(void *a)
{
    (void)a;
    dsched_sleep_until_us(60);
    if (dsched_mutex_lock(&r4_m, 3000) == 0) {
        r4_wgot++;
        (void)dsched_mutex_unlock(&r4_m);
    }
    FOREVER_SLEEP
}
static void r4_mk(void *a)
{
    (void)a;
    (void)dsched_mutex_lock(&r4_m, DSCHED_FOREVER);
    dsched_sleep_until_us(100);
    (void)dsched_mutex_unlock(&r4_m);
    FOREVER_SLEEP
}
static void r4_mfault(void *a)
{
    (void)a;
    dsched_task_t *t = dsched_g.core[sim_core()].cur;
    if (t != r4_v || r4_hooks != 0 || r4_v->state == DSCHED_ST_ZOMBIE) {
        return;
    }
    if (r4_v->held != NULL && (r4_v->wait_kind & DSCHED_WK_HANDED) == 0u) {
        return;
    }
    dsched_stack_fault();
    dsched_port_switch_request();
}

static void test_a_mutex_handed_to_a_task_that_a_stack_fault_ends_goes_to_the_next_waiter(void)
{
    static const dsched_hooks_t hk = { .stack_overflow = r4_ovf, .task_dead = r4_gone };
    unsigned stuck = 0, faulted = 0;
    for (uint32_t k = 1; k <= 600; k++) {
        sim_cfg_t c;
        memset(&c, 0, sizeof c);
        c.chooser = chr_;
        c.kernel_cost_us = 1u + k % 4u;
        c.hooks = &hk;
        rs = k * 7919u;
        r4_hooks = r4_dead = r4_wgot = 0;
        sim_reset(&c);
        dsched_mutex_init(&r4_m, false);
        s2_service();
        dsched_task_cfg_t q = cfg_of("V", r4_mv, NULL, 5, DSCHED_FIFO, 1);
        q.stack = r4_vs;
        q.stack_size = sizeof r4_vs;
        r4_v = &r4_v0;
        (void)dsched_task_init(r4_v, &q);
        (void)sim_spawn("W", r4_mw, NULL, 4, DSCHED_FIFO, 0);
        (void)sim_spawn("K", r4_mk, NULL, 6, DSCHED_FIFO, 0);
        sim_at(95u + k % 15u, 1, r4_mfault, NULL);
        sim_run_until(6000);
        if (r4_hooks != 0) {
            faulted++;
            if (r4_wgot != 1 || r4_m.owner != NULL || sim_violation() != NULL) {
                stuck++;
            }
        }
    }
    CHECK(faulted > 0u);
    CHECK_INT(stuck, 0);
}

/* ---- A waiter that a set served and whose timeout expires before it runs got its result ---- */

#define R4_N 16u
static dsched_evgrp_t r4_dg;
static int r4_dt_ret;
static uint64_t r4_dt_off, r4_dt_set;

static void r4_dw(void *a) { (void)a; (void)dsched_evgrp_wait(&r4_dg, 1u, true, false, DSCHED_FOREVER, NULL); FOREVER_SLEEP }
static void r4_dt(void *a)
{
    (void)a;
    r4_dt_ret = dsched_evgrp_wait(&r4_dg, 1u, true, false, 1500u + r4_dt_off - sim_now(), NULL);
    FOREVER_SLEEP
}
static void r4_dset_task(void *a)
{
    (void)a;
    dsched_sleep_until_us(1500);
    r4_dt_set = sim_now();
    (void)dsched_evgrp_set(&r4_dg, 1u, NULL);
    FOREVER_SLEEP
}

static void test_a_waiter_served_by_a_set_whose_timeout_ends_before_it_runs_returns_its_result(void)
{
    /* The last waiter of a long batch, on the other core, with its deadline anywhere from just after the set's first hold to well after
     * the set: a set that served it has handed it the result, and the timer that fires before the waiter runs does not take it back. */
    unsigned wrong = 0;
    for (uint64_t off = 10; off < 400; off += 3) {
        for (uint32_t k = 1; k <= 3; k++) {
            begin_rand(k, 4, NULL);
            dsched_evgrp_init(&r4_dg);
            r4_dt_ret = 99;
            r4_dt_off = off;
            for (unsigned i = 0; i < R4_N; i++) {
                CHECK(sim_spawn("w", r4_dw, NULL, 5, DSCHED_FIFO, 1) != NULL);
            }
            CHECK(sim_spawn("T", r4_dt, NULL, 4, DSCHED_FIFO, 1) != NULL);
            CHECK(sim_spawn("S", r4_dset_task, NULL, 9, DSCHED_FIFO, 0) != NULL);
            sim_run_until(5000);
            if (1500u + off > r4_dt_set + 20u && r4_dt_ret != 0) {
                wrong++;
            }
        }
    }
    CHECK_INT(wrong, 0);
}
#endif

/* ---- The windows of more demoted hard tasks than one tick promotes end together: the rest follow at once ---- */

static uint64_t r4_first[8];

static void r4_hard(void *a)
{
    unsigned i = (unsigned)(uintptr_t)a;
    for (;;) {
        sim_work(10);
        if (r4_first[i] == 0u && sim_now() >= 10000u) {
            r4_first[i] = sim_now();
        }
    }
}
static void r4_hard_late(void *a) { dsched_sleep_until_us(10005); r4_hard(a); }
static void r4_spin(void *a) { (void)a; for (;;) { sim_work(50); } }

static void test_the_demoted_hard_task_a_tick_could_not_promote_is_promoted_at_once_and_before_a_task_woken_after_it(void)
{
    /* Five demoted tasks whose windows end together, four to a tick: the fifth is promoted by the immediate tick the first sets, so it
     * is queued before the equal task that wakes five microseconds into the new windows. Promoted by the tick that ends the first
     * task's budget instead, it would be queued behind that task. */
    sim_begin(1, NULL);
    memset(r4_first, 0, sizeof r4_first);
    for (int i = 0; i < 5; i++) {
        dsched_task_cfg_t g = cfg_of("h", r4_hard, (void *)(uintptr_t)i, 64, DSCHED_FIFO, 0);
        g.budget_us = 100;
        g.period_us = 10000;
        CHECK(sim_spawn_cfg(&g) != NULL);
    }
    dsched_task_cfg_t g = cfg_of("l", r4_hard_late, (void *)(uintptr_t)5, 64, DSCHED_FIFO, 0);
    g.budget_us = 100;
    g.period_us = 10000;
    CHECK(sim_spawn_cfg(&g) != NULL);
    CHECK(sim_spawn("S", r4_spin, NULL, 1, DSCHED_ORDINARY, 0) != NULL);
    sim_run_until(12000);
    CHECK(r4_first[4] != 0u && r4_first[5] != 0u);
    CHECK(r4_first[4] < r4_first[5]);
    if (r4_first[4] >= r4_first[5]) {
        fprintf(stderr, "  the fifth demoted task ran at %llu us, the task woken at 10005 us at %llu\n", (unsigned long long)r4_first[4], (unsigned long long)r4_first[5]);
    }
}

#if DSCHED_SIM_CORES > 1
/* ---- A task stopped inside a critical section takes nothing from a non-blocking call, and the call says why ---- */

static dsched_task_t *r4_gv;
static dsched_queue_t r4_gq;
static uint32_t       r4_gqb[4];
static dsched_sem_t   r4_gs;
static dsched_mutex_t r4_gm;
static int            r4_gkind, r4_gwrong_code, r4_gerr;
static uint64_t       r4_gret, r4_gk;

static void r4_gvictim(void *a)
{
    (void)a;
    for (;;) {
        dsched_irq_t s = dsched_port_irq_off();
        sim_work(20);
        int r;
        int want = -DSCHED_ETIMEDOUT;
        if (r4_gkind == 0) {
            uint32_t v;
            r = dsched_queue_receive(&r4_gq, &v, 0);
            if (r == 0) {
                (void)dsched_queue_send(&r4_gq, &v, false, 0, NULL);
            }
        } else if (r4_gkind == 1) {
            r = dsched_sem_take(&r4_gs, 0);
            if (r == 0) {
                (void)dsched_sem_give(&r4_gs, NULL);
            }
        } else {
            r = dsched_mutex_lock(&r4_gm, 0);
            want = -DSCHED_EBUSY;
            if (r == 0) {
                (void)dsched_mutex_unlock(&r4_gm);
            }
        }
        if (r != 0) {
            r4_gerr++;
            r4_gwrong_code += r != want ? 1 : 0;
        }
        sim_work(5);
        dsched_port_irq_restore(s);
        sim_work(1);
    }
}
static void r4_gstopper(void *a)
{
    (void)a;
    dsched_sleep_until_us(1000u + r4_gk);
    (void)dsched_task_suspend(r4_gv);
    r4_gret = sim_now();
    FOREVER_SLEEP
}

static void test_a_non_blocking_call_in_a_critical_section_of_a_stopped_task_takes_nothing_and_says_busy(void)
{
    /* The object always has what the call asks for, so the call fails only when the gate refuses it: the task was stopped by the other
     * core while it ran masked, and a task that is stopped takes nothing. Both cores must come back (the stopper waits for the victim's
     * core with its own interrupts off). A trylock says busy, a take or a receive says timed out. */
    for (r4_gkind = 0; r4_gkind < 3; r4_gkind++) {
        unsigned hung = 0;
        r4_gerr = r4_gwrong_code = 0;
        for (uint32_t k = 1; k <= 60; k++) {
            begin_rand(k, 1, NULL);
            r4_gk = k % 45u;
            r4_gret = 0;
            dsched_queue_init(&r4_gq, r4_gqb, 4, 4);
            { uint32_t it = 3; (void)dsched_queue_send(&r4_gq, &it, false, 0, NULL); }
            dsched_sem_init(&r4_gs, 1, 1);
            dsched_mutex_init(&r4_gm, false);
            r4_gv = sim_spawn("V", r4_gvictim, NULL, 5, DSCHED_FIFO, 1);
            (void)sim_spawn("S", r4_gstopper, NULL, 5, DSCHED_FIFO, 0);
            sim_run_until(8000);
            hung += r4_gret == 0u ? 1u : 0u;
        }
        CHECK_INT(hung, 0);
        CHECK(r4_gerr > 0);
        CHECK_INT(r4_gwrong_code, 0);
    }
}

/* ---- The walk over the demoted tasks goes on when the task under its cursor leaves the queue ---- */

#define R4_HN 12u
static dsched_task_t *r4_ht[R4_HN];
static unsigned       r4_hv;
static uint64_t       r4_hfirst[R4_HN];

static void r4_hardw(void *a)
{
    unsigned i = (unsigned)(uintptr_t)a;
    for (;;) {
        sim_work(10);
        if (r4_hfirst[i] == 0u && sim_now() >= 10000u) {
            r4_hfirst[i] = sim_now();
        }
    }
}
static void r4_hstop(void *a)
{
    dsched_sleep_until_us(10000u + (uint64_t)(uintptr_t)a);
    (void)dsched_task_suspend(r4_ht[r4_hv]);
    FOREVER_SLEEP
}

static void test_the_tasks_a_walk_has_not_reached_are_promoted_when_the_task_at_its_cursor_is_stopped(void)
{
    /* Twelve demoted tasks whose windows end together are promoted four to a hold. One of them is stopped, by a task of the other core, after the
     * first walk and before the second: whichever one the cursor stood on, the others are promoted in their window, and the list is
     * intact. */
    unsigned late = 0, broken = 0;
    for (uint32_t k = 1; k <= 288; k++) {
        begin_rand(k, 4, NULL);
        memset(r4_hfirst, 0, sizeof r4_hfirst);
        r4_hv = k % R4_HN;
        for (unsigned i = 0; i < R4_HN; i++) {
            dsched_task_cfg_t g = cfg_of("h", r4_hardw, (void *)(uintptr_t)i, 64, DSCHED_FIFO, 0);
            g.budget_us = 100;
            g.period_us = 10000;
            r4_ht[i] = sim_spawn_cfg(&g);
            CHECK(r4_ht[i] != NULL);
        }
        CHECK(sim_spawn("S", r4_spin, NULL, 1, DSCHED_ORDINARY, 0) != NULL);
        CHECK(sim_spawn("X", r4_hstop, (void *)(uintptr_t)((k / 12u) * 3u), 20, DSCHED_FIFO, 1) != NULL);
        sim_run_until(13000);
        broken += sim_violation() != NULL ? 1u : 0u;
        for (unsigned i = 0; i < R4_HN; i++) {
            late += (i != r4_hv && (r4_hfirst[i] == 0u || r4_hfirst[i] > 12500u)) ? 1u : 0u;
        }
    }
    CHECK_INT(broken, 0);
    CHECK_INT(late, 0);
}

/* ---- A group destroyed with waiters (all parked before the destroyer starts, as dsched.h requires): the destroyer cannot be stopped between two wakes, and no waiter names the dead group ---- */

static dsched_evgrp_t r4_xg;
static int r4_xwoke;
static dsched_task_t *r4_xd;

static void r4_xw(void *a)
{
    (void)a;
    (void)dsched_evgrp_wait(&r4_xg, 1u, false, false, DSCHED_FOREVER, NULL);
    if (r4_xwoke == 0) {
        memset(&r4_xg, 0xA5, sizeof r4_xg);
    }
    r4_xwoke++;
    FOREVER_SLEEP
}
static void r4_xdeinit(void *a) { (void)a; dsched_sleep_until_us(1000); dsched_evgrp_deinit(&r4_xg); FOREVER_SLEEP }
static void r4_xkill(void *a)
{
    dsched_sleep_until_us(1005u + (uint64_t)(uintptr_t)a);
    (void)dsched_task_delete(r4_xd);
    FOREVER_SLEEP
}
static dsched_mutex_t r4_xm;
static int r4_hgot;
static void r4_xwm(void *a)
{
    (void)dsched_mutex_lock(&r4_xm, DSCHED_FOREVER);
    (void)dsched_evgrp_wait(&r4_xg, 1u, false, false, DSCHED_FOREVER, NULL);
    r4_xwoke++;
    (void)dsched_mutex_unlock(&r4_xm);
    (void)a;
    FOREVER_SLEEP
}
static void r4_xh(void *a)
{
    dsched_sleep_until_us(1000u + (uint64_t)(uintptr_t)a);
    if (dsched_mutex_lock(&r4_xm, DSCHED_FOREVER) == 0) {
        r4_hgot++;
        (void)dsched_mutex_unlock(&r4_xm);
    }
    FOREVER_SLEEP
}

static void test_a_destroyer_deleted_between_two_wakes_of_a_group_leaves_no_waiter_asleep(void)
{
    unsigned lost = 0;
    for (uint32_t k = 1; k <= 300; k++) {
        begin_rand(k, 1, NULL);
        dsched_evgrp_init(&r4_xg);
        r4_xwoke = 0;
        for (int i = 0; i < 8; i++) {
            (void)sim_spawn("w", r4_xw, NULL, 4, DSCHED_FIFO, 0);
        }
        r4_xd = sim_spawn("D", r4_xdeinit, NULL, 9, DSCHED_FIFO, 0);
        (void)sim_spawn("K", r4_xkill, (void *)(uintptr_t)(k % 25u), 9, DSCHED_FIFO, 1);
        sim_run_until(5000);
        lost += (sim_violation() != NULL || r4_xwoke < 8) ? 1u : 0u;
    }
    CHECK_INT(lost, 0);
}

static void test_a_waiter_of_a_destroyed_group_that_inherits_a_priority_is_kept_in_the_batch_and_woken(void)
{
    /* The last of eight waiters owns a mutex a task of a higher level then asks for, while the destroyer is still waking the others:
     * its level rises, and it is put back in the list it waits in, which is the destroyer's batch and not the group. */
    unsigned bad = 0;
    for (uint32_t k = 1; k <= 300; k++) {
        begin_rand(k, 4, NULL);
        dsched_evgrp_init(&r4_xg);
        dsched_mutex_init(&r4_xm, false);
        r4_xwoke = 0;
        r4_hgot = 0;
        for (int i = 0; i < 8; i++) {
            (void)sim_spawn("w", i == 7 ? r4_xwm : r4_xw, NULL, (uint8_t)(12 - i), DSCHED_FIFO, 1);
        }
        (void)sim_spawn("D", r4_xdeinit, NULL, 20, DSCHED_FIFO, 0);
        (void)sim_spawn("H", r4_xh, (void *)(uintptr_t)(k % 40u), 25, DSCHED_FIFO, 1);
        sim_run_until(5000);
        bad += (sim_violation() != NULL || r4_xwoke < 8 || r4_hgot != 1) ? 1u : 0u;
    }
    CHECK_INT(bad, 0);
}

/* ---- A stop that lands while a task is coming back from the gate is not lost ---- */

static dsched_sem_t r5_gs;
static dsched_task_t *r5_gv;
static volatile unsigned r5_gruns;
static unsigned r5_gran_stopped;

static void r5_gvictim(void *a)
{
    (void)a;
    for (;;) {
        (void)dsched_sem_take(&r5_gs, 15);
        r5_gruns++;
    }
}
static void r5_gstopper(void *a)
{
    uint64_t d = (uint64_t)(uintptr_t)a;
    dsched_sleep_until_us(200);
    for (int i = 0; i < 12; i++) {
        (void)dsched_task_suspend(r5_gv);
        unsigned seen = r5_gruns;
        sim_work(80);
        r5_gran_stopped += r5_gruns != seen ? 1u : 0u;
        dsched_task_resume(r5_gv);
        sim_work(d);
    }
    FOREVER_SLEEP
}

static void test_a_stop_that_lands_as_a_task_comes_back_from_the_gate_is_not_lost(void)
{
    /* A task that blocks with a timeout is stopped, resumed and stopped again at once, after a delay that is swept over the time its
     * core needs to switch it in: once a suspend has returned, the task runs nothing (here: its timeout does not wake it) until it is
     * resumed. */
    unsigned ran = 0, broken = 0;
    for (uint32_t k = 1; k <= 400; k++) {
        begin_rand(k, k % 3u == 0u ? 4u : (k & 1u), NULL);
        dsched_sem_init(&r5_gs, 1, 0);
        r5_gran_stopped = 0;
        r5_gruns = 0;
        r5_gv = sim_spawn("V", r5_gvictim, NULL, 5, DSCHED_FIFO, 1);
        (void)sim_spawn("S", r5_gstopper, (void *)(uintptr_t)(k % 41u), 5, DSCHED_FIFO, 0);
        sim_run_until(6000);
        broken += sim_violation() != NULL ? 1u : 0u;
        ran += r5_gran_stopped;
    }
    CHECK_INT(broken, 0);
    CHECK_INT(ran, 0);
}

/* ---- The cursor of the walk over the demoted tasks: the harm of losing it, measured ---- */

#define R5_CN 32u
static dsched_task_t *r5_ct[R5_CN];
static unsigned r5_chit;
static uint64_t r5_clate;

static int r5_cchooser(unsigned n, const sim_action_t *acts, void *user)
{
    for (unsigned i = 0; i < R5_CN; i++) {
        const dsched_task_t *t = r5_ct[i];
        if (t != NULL && t->state == DSCHED_ST_READY && (t->cls.flags & DSCHED_CF_DEMOTED) != 0u) {
            uint64_t e = ((uint64_t)t->cls.window_end_hi << 32) | t->cls.window_end_us;
            if (sim_now() > e && sim_now() - e > r5_clate) {
                r5_clate = sim_now() - e;
            }
        }
    }
    return chr_(n, acts, user);
}
static void r5_chog(void *a) { (void)a; for (;;) { sim_work(50); } }
static void r5_cremover(void *a)
{
    (void)a;
    for (;;) {
        const dsched_node_t *c = dsched_g.core[0].dem_cur;
        if (c != NULL && c != &dsched_g.core[0].rq && r5_chit == 0u) {
            dsched_task_t *t = DSCHED_TASK_OF_LINK(c);
            for (unsigned i = 0; i < R5_CN; i++) {
                if (r5_ct[i] == t) {
                    r5_chit++;
                    (void)dsched_task_suspend(t);
                }
            }
        }
        sim_work(1);
    }
}

static void r5_cursor_run(uint32_t cost, bool stagger, bool remove)
{
    r5_chit = 0;
    r5_clate = 0;
    sim_cfg_t k;
    memset(&k, 0, sizeof k);
    k.chooser = r5_cchooser;
    k.kernel_cost_us = cost;
    rs = 5u;
    sim_reset(&k);
    for (unsigned i = 0; i < R5_CN; i++) {
        dsched_task_cfg_t c = cfg_of("h", r5_chog, NULL, 64, DSCHED_FIFO, 0);
        c.budget_us = 100;
        c.period_us = stagger ? 20000u + 777u * i : 20000u;
        r5_ct[i] = sim_spawn_cfg(&c);
    }
    (void)sim_spawn("svc", r5_chog, NULL, 5, DSCHED_FIFO, 0);
    if (remove) {
        (void)sim_spawn("rm", r5_cremover, NULL, 5, DSCHED_FIFO, DSCHED_NUM_CORES - 1);
    }
    (void)sim_run_until(100000);
    CHECK(sim_violation() == NULL);
    CHECK(!remove || r5_chit == 1u);
    CHECK(r5_clate <= 500u);
    CHECK(sim_timer_irqs(0) < 1000ul);
}

static void test_the_task_under_the_cursor_of_the_walk_is_removed_and_the_walk_goes_on_in_time(void)
{
    /* 32 demoted hard tasks whose windows end together are walked eight at a time. The task the cursor stands on is suspended by the
     * other core between two interrupts. The walk must go on from the next node: the windows are served within a few interrupts' time,
     * and the core is not interrupted again and again for a walk that does not progress. */
    for (uint32_t cost = 1; cost <= 4; cost += 3) {
        r5_cursor_run(cost, false, true);
    }
}

static void test_demoted_hard_tasks_whose_windows_end_one_after_the_other_are_each_refilled_in_time(void)
{
    /* The walk records the earliest end of the windows it did not serve, so the next one comes when that one ends. */
    for (uint32_t cost = 0; cost <= 4; cost += 2) {
        r5_cursor_run(cost, true, false);
    }
}

/* ---- A receive that wakes a sender and a receiver: the copy, the item size, and the second wake ---- */

static dsched_queue_t r5_q;
static uint32_t r5_qbuf[16];
static dsched_task_t *r5_qr[3];
static dsched_task_t *r5_qs;
static unsigned r5_qthief_seen_blocked, r5_qthief_got;
static int r5_qp_r3;

static void r5_qrecv(void *a)
{
    uint32_t it;
    (void)a;
    (void)dsched_queue_receive(&r5_q, &it, DSCHED_FOREVER);
    FOREVER_SLEEP
}
static void r5_qhog(void *a) { (void)a; dsched_sleep_until_us(100); for (;;) { sim_work(50); } }
static void r5_qsender(void *a)
{
    uint32_t it = 1;
    (void)a;
    dsched_sleep_until_us(200);
    (void)dsched_queue_send(&r5_q, &it, false, 0, NULL);
    (void)dsched_queue_send(&r5_q, &it, false, 0, NULL);
    (void)dsched_queue_send(&r5_q, &it, false, DSCHED_FOREVER, NULL);
    FOREVER_SLEEP
}
static void r5_qp(void *a)
{
    uint32_t it;
    (void)a;
    dsched_sleep_until_us(300);
    (void)dsched_queue_receive(&r5_q, &it, 0);
    r5_qp_r3 = r5_qr[2]->state;
    FOREVER_SLEEP
}
static void r5_qthief(void *a)
{
    uint32_t it;
    dsched_sleep_until_us(300u + (uint64_t)(uintptr_t)a);
    if (dsched_queue_receive(&r5_q, &it, 0) == 0) {
        r5_qthief_got++;
        r5_qthief_seen_blocked += r5_qr[2]->state == DSCHED_ST_BLOCKED ? 1u : 0u;
    }
    FOREVER_SLEEP
}

static void test_a_receive_that_wakes_a_sender_and_a_receiver_wakes_the_second_only_while_an_item_is_left(void)
{
    /* Three receivers wait, two items are sent so that the first two are woken but cannot run (a spinner above them on their core), and
     * a third send blocks. The next receive takes an item, wakes the sender and, if an item is left, the third receiver. A thief of the other core takes the last item at a swept time: when it does so before the second hold looks, the third
     * receiver stays asleep. */
    unsigned spurious = 0;
    for (uint32_t k = 1; k <= 80; k++) {
        begin_rand(k, 4, NULL);
        CHECK_INT(dsched_queue_init(&r5_q, r5_qbuf, 4, 2), 0);
        r5_qthief_got = r5_qthief_seen_blocked = 0;
        r5_qp_r3 = -1;
        for (unsigned i = 0; i < 3; i++) {
            r5_qr[i] = sim_spawn("r", r5_qrecv, NULL, 5, DSCHED_FIFO, 1);
        }
        (void)sim_spawn("hog", r5_qhog, NULL, 30, DSCHED_FIFO, 1);
        r5_qs = sim_spawn("S", r5_qsender, NULL, 8, DSCHED_FIFO, 0);
        (void)sim_spawn("P", r5_qp, NULL, 10, DSCHED_FIFO, 0);
        if (k > 20) {
            (void)sim_spawn("T", r5_qthief, (void *)(uintptr_t)(k - 21u), 40, DSCHED_FIFO, 1);
        }
        sim_run_until(800);
        if (k > 20 && r5_qthief_got != 0u && r5_qthief_seen_blocked != 0u) {
            spurious += r5_qp_r3 != (int)DSCHED_ST_BLOCKED ? 1u : 0u;
        }
        CHECK(sim_violation() == NULL);
    }
    CHECK_INT(spurious, 0);
}

static unsigned long r5_takes_of_receive(uint32_t items)
{
    uint32_t it = 7, out;
    CHECK_INT(dsched_queue_init(&r5_q, r5_qbuf, 4, 4), 0);
    for (uint32_t i = 0; i < items; i++) {
        CHECK_INT(dsched_queue_send(&r5_q, &it, false, 0, NULL), 0);
    }
    unsigned long before = sim_core_lock_takes();
    CHECK_INT(dsched_queue_receive(&r5_q, &out, 0), 0);
    return sim_core_lock_takes() - before;
}

static void test_a_receive_that_leaves_an_item_wakes_the_next_receiver_in_a_hold_of_its_own(void)
{
    /* The copy and two wakes in one hold passed the hold limit (ADR 086): when an item is left, the second wake takes the lock again. */
    begin_rand(1, 0, NULL);
    unsigned long one = r5_takes_of_receive(1);
    begin_rand(1, 0, NULL);
    unsigned long two = r5_takes_of_receive(2);
    CHECK_INT(two, one + 1u);
}

static void test_an_item_of_a_size_that_is_not_a_multiple_of_four_is_copied_whole(void)
{
    static uint32_t buf[64];
    for (uint32_t size = 1; size <= 23; size++) {
        begin_rand(size, 0, NULL);
        CHECK_INT(dsched_queue_init(&r5_q, buf, size, 2), 0);
        uint32_t in[8], out[8];
        memset(in, 0, sizeof in);
        memset(out, 0xEE, sizeof out);
        for (uint32_t i = 0; i < size; i++) {
            ((uint8_t *)in)[i] = (uint8_t)(0x30u + i);
        }
        CHECK_INT(dsched_queue_send(&r5_q, in, false, 0, NULL), 0);
        CHECK_INT(dsched_queue_receive(&r5_q, out, 0), 0);
        CHECK(memcmp(in, out, size) == 0);
    }
}
/* ---- The gate does not apply to an interrupt handler ---- */

static unsigned r5_ihits, r5_ifail;
static void r5_ihandler(void *a)
{
    (void)a;
    r5_ihits++;
    if (dsched_sem_take(&r4_gs, 0) != 0) {
        r5_ifail++;
    } else {
        (void)dsched_sem_give(&r4_gs, NULL);
    }
}

static void test_a_handler_that_takes_what_is_there_succeeds_while_the_task_it_interrupted_is_being_stopped(void)
{
    /* The gate speaks for the task that calls: a handler that runs on the core of a task with a stop pending is not refused. */
    r5_ihits = r5_ifail = 0;
    r4_gkind = 1;
    for (uint32_t k = 1; k <= 120; k++) {
        begin_rand(k, k % 3u == 0u ? 4u : (k & 1u), NULL);
        r4_gk = k % 45u;
        r4_gret = 0;
        dsched_sem_init(&r4_gs, 1, 1);
        r4_gv = sim_spawn("V", r4_gvictim, NULL, 5, DSCHED_FIFO, 1);
        (void)sim_spawn("S", r4_gstopper, NULL, 5, DSCHED_FIFO, 0);
        for (uint32_t j = 0; j < 4; j++) {
            sim_at(1000u + (k % 45u) + j * 3u, 1, r5_ihandler, NULL);
        }
        sim_run_until(3000);
    }
    CHECK(r5_ihits > 0u);
    CHECK_INT(r5_ifail, 0);
}
#endif

int main(void)
{
#if DSCHED_SIM_CORES > 1
    test_a_result_given_back_by_a_delete_from_the_other_core_is_not_taken_again_by_the_victim();
    test_a_suspend_of_a_task_resumed_before_its_core_takes_the_interrupt_returns();
    test_two_tasks_deleting_each_other_leave_neither_in_no_list();
    test_two_tasks_suspending_each_other_both_come_back_when_resumed();
    test_a_task_deleted_while_it_enters_an_event_group_wait_does_not_park_in_it();
    test_a_task_suspended_while_it_enters_an_event_group_wait_stays_suspended();
    test_the_stack_overflow_hook_is_called_with_the_scheduler_lock_open();
    test_an_event_group_wakes_one_waiter_in_each_hold_and_clears_its_bits_before_the_first_wake();
    test_a_task_woken_while_it_is_still_on_its_core_goes_behind_its_equal();
    test_a_budget_spent_when_the_task_is_switched_out_is_not_given_again_at_once();
    test_a_hard_task_switched_in_after_its_window_ended_gets_the_next_window();
    test_an_ordinary_task_stolen_by_an_idle_core_is_charged_for_the_time_it_runs_there();
#endif
#if DSCHED_SIM_CORES == 4
    test_a_second_any_task_allowed_on_an_idle_core_is_offered_when_the_first_is_not();
    test_an_any_task_woken_while_the_task_of_its_home_core_is_stopped_then_resumed_is_offered();
#endif
#if DSCHED_SIM_CORES > 1
    test_a_give_from_the_other_core_is_not_held_up_by_every_timer_that_expires_together();
    test_a_victim_whose_deleter_is_deleted_in_the_middle_is_not_left_a_zombie_for_good();
    test_a_setter_deleted_in_the_middle_of_a_set_leaves_no_waiter_asleep();
    test_an_equal_woken_from_the_busy_home_core_shares_the_idle_core_with_the_stolen_task();
    test_an_equal_woken_by_an_interrupt_on_the_core_of_the_stolen_task_shares_that_core();
    test_a_task_ended_by_a_stack_fault_is_in_no_wait_list_and_is_handed_back_once();
    test_a_mutex_handed_to_a_task_that_a_stack_fault_ends_goes_to_the_next_waiter();
    test_a_waiter_served_by_a_set_whose_timeout_ends_before_it_runs_returns_its_result();
    test_a_non_blocking_call_in_a_critical_section_of_a_stopped_task_takes_nothing_and_says_busy();
    test_the_tasks_a_walk_has_not_reached_are_promoted_when_the_task_at_its_cursor_is_stopped();
    test_a_destroyer_deleted_between_two_wakes_of_a_group_leaves_no_waiter_asleep();
    test_a_waiter_of_a_destroyed_group_that_inherits_a_priority_is_kept_in_the_batch_and_woken();
    test_a_stop_that_lands_as_a_task_comes_back_from_the_gate_is_not_lost();
    test_the_task_under_the_cursor_of_the_walk_is_removed_and_the_walk_goes_on_in_time();
    test_a_handler_that_takes_what_is_there_succeeds_while_the_task_it_interrupted_is_being_stopped();
    test_demoted_hard_tasks_whose_windows_end_one_after_the_other_are_each_refilled_in_time();
    test_a_receive_that_wakes_a_sender_and_a_receiver_wakes_the_second_only_while_an_item_is_left();
    test_a_receive_that_leaves_an_item_wakes_the_next_receiver_in_a_hold_of_its_own();
    test_an_item_of_a_size_that_is_not_a_multiple_of_four_is_copied_whole();
#endif
    test_a_second_give_on_a_binary_semaphore_that_returned_zero_gave_a_token_that_is_taken();
    test_the_item_sent_to_a_receiver_that_is_stopped_before_it_runs_reaches_the_next_receiver();
    test_a_slot_freed_for_a_sender_that_is_stopped_before_it_runs_reaches_the_next_sender();
    test_a_round_robin_task_that_blocked_starts_its_next_slice_whole();
    test_a_slice_kept_when_the_peer_left_is_dropped_when_the_task_blocks();
    test_a_hard_task_keeps_the_grid_of_its_windows_when_the_tick_that_ends_one_is_late();
    test_the_demoted_hard_task_a_tick_could_not_promote_is_promoted_at_once_and_before_a_task_woken_after_it();
    return t_report("test_dsched_review3");
}
