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

/* A mutex whose owner is deleted stays held (C2): only a mutex the victim did not own when it was deleted can have lost its result. */
static int d_owned;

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
    d_owned = d_obj == 0 && dm.owner == dv;
    if (dsched_task_delete(dv) == 0) {
        d_del = 1;
    }
    FOREVER_SLEEP
}

static void test_a_result_given_back_by_a_delete_from_the_other_core_is_not_taken_again_by_the_victim(void)
{
    static const char *const nm[] = { "mutex", "semaphore", "queue" };
    for (uint32_t cost = 0; cost < 2; cost++) {
        for (d_obj = 0; d_obj < 3; d_obj++) {
            unsigned lost = 0;
            uint32_t first = 0;
            for (uint32_t s = 1; s <= 400; s++) {
                begin_rand(s, cost, NULL);
                d_gap = cost != 0 ? (int)(s % 4) : 0;
                d_got = d_del = 0;
                dsched_mutex_init(&dm, false);
                dsched_sem_init(&dse, 1, 0);
                dsched_queue_init(&dq, dqb, 4, 2);
                sim_spawn("K", d_killer, NULL, 5, DSCHED_FIFO, 0);
                dv = sim_spawn("V", d_victim, NULL, 5, DSCHED_FIFO, 1);
                sim_run_until(2000);
                bool gone = d_del != 0 && d_got == 0 && !d_owned &&
                            (d_obj == 0 ? dm.depth != 0 : d_obj == 1 ? dse.count == 0 : dq.count == 0);
                if (gone) {
                    lost++;
                    first = first != 0 ? first : s;
                }
            }
            CHECK_INT(lost, 0);
            if (lost != 0) {
                fprintf(stderr, "  %s, kernel cost %u us: the result went with the deleted waiter in %u of 400 seeds (first %u)\n",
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

#if DSCHED_SIM_CORES == 2   /* with more, an idle core takes the equal and the race the check needs does not happen */
static uint64_t wq_order[4];
static unsigned wq_n;
static dsched_sem_t wq_s;

static void wq_w(void *a) { (void)a; sim_work(50); (void)dsched_sem_take(&wq_s, DSCHED_FOREVER); if (wq_n < 4u) { wq_order[wq_n++] = 1u; } for (;;) { sim_work(100); if (wq_n < 4u) { wq_order[wq_n++] = 1u; } } }
static void wq_e(void *a) { (void)a; for (;;) { sim_work(100); if (wq_n < 4u) { wq_order[wq_n++] = 2u; } } }
static void wq_give(void *a) { (void)a; (void)dsched_sem_give(&wq_s, NULL); }

static void test_a_task_woken_while_it_is_still_on_its_core_goes_behind_its_equal(void)
{
    unsigned raced = 0;
    for (uint32_t s = 1; s <= 60; s++) {
        begin_rand(s, 1, NULL);
        wq_n = 0;
        memset(wq_order, 0, sizeof wq_order);
        dsched_sem_init(&wq_s, 2, 0);
        sim_spawn("w", wq_w, NULL, 5, DSCHED_RR, 0);
        sim_spawn("e", wq_e, NULL, 5, DSCHED_RR, 0);
        sim_at(50u + s % 3u, 1, wq_give, NULL);
        sim_run_until(3000);
        raced += wq_order[0] == 2u;
    }
    CHECK(raced > 0u);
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

int main(void)
{
#if DSCHED_SIM_CORES > 1
    test_a_result_given_back_by_a_delete_from_the_other_core_is_not_taken_again_by_the_victim();
    test_a_suspend_of_a_task_resumed_before_its_core_takes_the_interrupt_returns();
    test_two_tasks_deleting_each_other_leave_neither_in_no_list();
#if DSCHED_SIM_CORES == 2
    test_a_task_woken_while_it_is_still_on_its_core_goes_behind_its_equal();
#endif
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
#endif
    test_a_second_give_on_a_binary_semaphore_that_returned_zero_gave_a_token_that_is_taken();
    test_the_item_sent_to_a_receiver_that_is_stopped_before_it_runs_reaches_the_next_receiver();
    test_a_slot_freed_for_a_sender_that_is_stopped_before_it_runs_reaches_the_next_sender();
    test_a_round_robin_task_that_blocked_starts_its_next_slice_whole();
    test_a_hard_task_keeps_the_grid_of_its_windows_when_the_tick_that_ends_one_is_late();
    return t_report("test_dsched_review3");
}
