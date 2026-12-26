/*
 * The cases the first proof did not have (SCHED-01 S5): faults of lib/sched that the simulator and the explorer let
 * through, each as a run with an assertion on the behaviour the spec promises and not on the mechanism.
 *
 * Several cases need kernel code to take virtual time (sim_cfg_t.kernel_cost_us), so that a window end or a timer comes
 * due inside a call; the others run on the stock model. LC is the last core: on one core it is core 0.
 */
#include "class_test.h"

#define LC (NC - 1)

static void begin_cost(uint32_t seed, const dsched_hooks_t *hooks, uint32_t cost_us)
{
    sim_cfg_t c;
    memset(&c, 0, sizeof c);
    c.seed = seed;
    c.hooks = hooks;
    c.kernel_cost_us = cost_us;
    sim_reset(&c);
}

static dsched_task_t *sp(const char *n, void (*f)(void *), void *a, uint8_t lv, dsched_policy_t p, int core)
{
    dsched_task_t *t = sim_spawn(n, f, a, lv, p, core);
    CHECK(t != NULL);
    return t;
}

static dsched_task_t *hard(const char *n, void (*f)(void *), int core, uint8_t lv, uint32_t budget, uint32_t period)
{
    dsched_task_cfg_t c = cfg_of(n, f, NULL, lv, DSCHED_FIFO, core);
    c.budget_us = budget;
    c.period_us = period;
    dsched_task_t *t = sim_spawn_cfg(&c);
    CHECK(t != NULL);
    return t;
}

/* ---- An inherited level sorts the task again among the equals it now outranks (a ready queue is ordered by level) ---- */

static dsched_mutex_t rs_m;
static uint64_t rs_got;

static void rs_low(void *a) { (void)a; (void)dsched_mutex_lock(&rs_m, DSCHED_FOREVER); sim_work(900); (void)dsched_mutex_unlock(&rs_m); }
static void rs_mid(void *a) { (void)a; dsched_sleep_us(100); sim_work(3000); }
static void rs_high(void *a)
{
    (void)a;
    dsched_sleep_us(200);
    (void)dsched_mutex_lock(&rs_m, DSCHED_FOREVER);
    rs_got = sim_now();
    (void)dsched_mutex_unlock(&rs_m);
}

static void test_an_owner_waiting_in_the_ready_queue_runs_ahead_of_tasks_the_waiter_outranks(void)
{
    for (uint32_t seed = 1; seed <= 4; seed++) {
        sim_begin(seed, NULL);
        rs_got = 0;
        dsched_mutex_init(&rs_m, false);
        sp("low", rs_low, NULL, 5, DSCHED_FIFO, 0);
        sp("mid1", rs_mid, NULL, 7, DSCHED_FIFO, 0);
        sp("mid2", rs_mid, NULL, 6, DSCHED_FIFO, 0);
        sp("high", rs_high, NULL, 20, DSCHED_FIFO, 0);
        sim_finish(20000);
        CHECK(rs_got != 0u);
        CHECK(rs_got <= 1500u);
    }
}

/* ---- Round robin: equals share the core under a preemptor that wakes more often than a slice ---- */

static void spin_5ms_preemptor(void *a)
{
    (void)a;
    for (;;) {
        dsched_sleep_us(5000);
        sim_work(50);
    }
}

static void test_round_robin_equals_both_run_under_a_preemptor_faster_than_a_slice(void)
{
    sim_begin(1, NULL);
    dsched_task_t *x = sp("x", spin_main, NULL, 5, DSCHED_RR, 0);
    dsched_task_t *y = sp("y", spin_main, NULL, 5, DSCHED_RR, 0);
    sp("h", spin_5ms_preemptor, NULL, 20, DSCHED_FIFO, 0);
    sim_finish(2000000);
    uint64_t cx = dsched_task_consumed_us(x);
    uint64_t cy = dsched_task_consumed_us(y);
    CHECK(cx >= 300000u);
    CHECK(cy >= 300000u);
    if (cx < 300000u || cy < 300000u) {
        fprintf(stderr, "  x ran %llu us, y %llu us in 2 s\n", (unsigned long long)cx, (unsigned long long)cy);
    }
}

/* ---- Round robin: equals share the core under a preemptor that an interrupt wakes more often than a slice ---- */

static dsched_sem_t ri_s;

static void ri_high(void *a)
{
    (void)a;
    for (;;) {
        (void)dsched_sem_take(&ri_s, DSCHED_FOREVER);
        sim_work(50);
    }
}
static void ri_kick(void *a) { (void)a; (void)dsched_sem_give(&ri_s, NULL); }

static void test_round_robin_equals_both_run_under_a_preemptor_woken_by_interrupts(void)
{
    sim_begin(1, NULL);
    dsched_sem_init(&ri_s, 1, 0);
    dsched_task_t *x = sp("x", spin_main, NULL, 5, DSCHED_RR, 0);
    dsched_task_t *y = sp("y", spin_main, NULL, 5, DSCHED_RR, 0);
    sp("h", ri_high, NULL, 20, DSCHED_FIFO, 0);
    for (uint64_t t = 3000; t < 2000000; t += 4000) {
        sim_at(t, 0, ri_kick, NULL);
    }
    sim_finish(2000000);
    CHECK(dsched_task_consumed_us(x) >= 800000u);
    CHECK(dsched_task_consumed_us(y) >= 800000u);
}

/* ---- Round robin: a task preempted inside its slice goes on before its equal, with what was left of the slice ---- */

static uint64_t pf_y_first;
static dsched_sem_t pf_s;

static void pf_y(void *a)
{
    (void)a;
    pf_y_first = sim_now();
    spin_main(NULL);
}
static void pf_h_sleeper(void *a)
{
    (void)a;
    dsched_sleep_until_us(1000);
    sim_work(10);
    for (;;) {
        (void)dsched_task_suspend(NULL);
    }
}
static void pf_h_isr(void *a)
{
    (void)a;
    (void)dsched_sem_take(&pf_s, DSCHED_FOREVER);
    sim_work(10);
    for (;;) {
        (void)dsched_task_suspend(NULL);
    }
}
static void pf_kick(void *a) { (void)a; (void)dsched_sem_give(&pf_s, NULL); }

static void test_a_round_robin_task_preempted_by_a_sleeper_waking_goes_on_before_its_equal(void)
{
    sim_begin(1, NULL);
    pf_y_first = 0;
    sp("x", spin_main, NULL, 5, DSCHED_RR, 0);
    sp("y", pf_y, NULL, 5, DSCHED_RR, 0);
    sp("h", pf_h_sleeper, NULL, 20, DSCHED_FIFO, 0);
    sim_finish(30000);
    CHECK(pf_y_first >= 9000u);
    if (pf_y_first < 9000u) {
        fprintf(stderr, "  the equal ran at %llu us, 1 ms into the slice of the preempted task\n", (unsigned long long)pf_y_first);
    }
}

static void test_a_round_robin_task_preempted_by_an_interrupt_waking_goes_on_before_its_equal(void)
{
    sim_begin(1, NULL);
    pf_y_first = 0;
    dsched_sem_init(&pf_s, 1, 0);
    sp("x", spin_main, NULL, 5, DSCHED_RR, 0);
    sp("y", pf_y, NULL, 5, DSCHED_RR, 0);
    sp("h", pf_h_isr, NULL, 20, DSCHED_FIFO, 0);
    sim_at(1000, 0, pf_kick, NULL);
    sim_finish(30000);
    CHECK(pf_y_first >= 9000u);
    if (pf_y_first < 9000u) {
        fprintf(stderr, "  the equal ran at %llu us, 1 ms into the slice of the preempted task\n", (unsigned long long)pf_y_first);
    }
}

/* ---- An ordinary task with a long history is not made to wait for the whole of it ---- */

static dsched_sem_t oh_s;
static uint64_t oh_got;

static void oh_shell(void *a)
{
    (void)a;
    for (int i = 0; i < 60; i++) {
        sim_work(1000000);
    }
    (void)dsched_sem_take(&oh_s, DSCHED_FOREVER);
    oh_got = sim_now();
}
static void oh_app(void *a) { (void)a; dsched_sleep_us(60500000); spin_main(NULL); }
static void oh_kick(void *a) { (void)a; (void)dsched_sem_give(&oh_s, NULL); }

static void test_an_ordinary_task_with_sixty_seconds_of_history_answers_within_a_fraction_of_a_second(void)
{
    sim_begin(1, NULL);
    dsched_sem_init(&oh_s, 1, 0);
    oh_got = 0;
    sp("shell", oh_shell, NULL, DSCHED_LEVEL_ORDINARY, DSCHED_ORDINARY, 0);
    sp("app", oh_app, NULL, DSCHED_LEVEL_ORDINARY, DSCHED_ORDINARY, 0);
    sim_at(61000000, 0, oh_kick, NULL);
    sim_finish(70000000);
    CHECK(oh_got != 0u);
    CHECK(oh_got >= 61000000u && oh_got <= 61300000u);
    if (oh_got > 61300000u) {
        fprintf(stderr, "  woken at 61.000 s, ran at %.3f s\n", (double)oh_got / 1e6);
    }
}

/* ---- An "any" task preempted at home goes to an idle core at once ---- */

static uint64_t ap_done;

static void ap_any(void *a) { (void)a; sim_work(1000); ap_done = sim_now(); }
static void ap_hog(void *a) { (void)a; dsched_sleep_until_us(500); sim_work(5000000); }
static void ap_first(void *a) { (void)a; sim_work(200); }

static void test_an_any_task_preempted_on_its_home_core_finishes_on_an_idle_one(void)
{
    if (!(NC > 1)) {
        return;
    }
    sim_begin(1, NULL);
    ap_done = 0;
    sp("first", ap_first, NULL, 10, DSCHED_FIFO, 0);
    sp("any", ap_any, NULL, 5, DSCHED_FIFO, DSCHED_CORE_ANY);
    sp("hog", ap_hog, NULL, 20, DSCHED_FIFO, 0);
    sim_finish(8000000);
    CHECK(ap_done != 0u);
    CHECK(ap_done <= 3000u);
    if (ap_done > 3000u) {
        fprintf(stderr, "  1 ms of work preempted at 0.5 ms ended at %.1f ms\n", (double)ap_done / 1e3);
    }
}

/* ---- Two "any" tasks woken in a row, with two idle cores: both start at once ---- */

static dsched_sem_t tw_s;
static uint64_t tw_at[2];

static void tw_task(void *a) { (void)a; (void)dsched_sem_take(&tw_s, DSCHED_FOREVER); sim_work(1000); tw_at[(intptr_t)a] = sim_now(); sim_work(3000000); }
static void tw_give(void *a) { (void)a; (void)dsched_sem_give(&tw_s, NULL); (void)dsched_sem_give(&tw_s, NULL); }

static void test_two_any_tasks_woken_together_run_on_two_idle_cores(void)
{
    if (!(NC >= 3)) {
        return;
    }
    for (uint32_t seed = 1; seed <= 40; seed++) {
        sim_begin(seed, NULL);
        dsched_sem_init(&tw_s, 9, 0);
        tw_at[0] = tw_at[1] = 0;
        sp("a0", tw_task, (void *)(intptr_t)0, 5, DSCHED_FIFO, DSCHED_CORE_ANY);
        sp("a1", tw_task, (void *)(intptr_t)1, 5, DSCHED_FIFO, DSCHED_CORE_ANY);
        sp("hog", ap_hog, NULL, 20, DSCHED_FIFO, LC);
        sim_at(2000, LC, tw_give, NULL);
        sim_finish(1000000);
        CHECK(tw_at[0] != 0u && tw_at[0] <= 4000u);
        CHECK(tw_at[1] != 0u && tw_at[1] <= 4000u);
    }
}

/* ---- Three "any" tasks woken in a row, with three idle cores: the first stolen leaves the others to the next thief ---- */

static dsched_sem_t th_s;
static uint64_t th_at[3];

static void th_task(void *a) { (void)dsched_sem_take(&th_s, DSCHED_FOREVER); sim_work(1000); th_at[(intptr_t)a] = sim_now(); sim_work(3000000); }
static void th_give(void *a) { (void)a; (void)dsched_sem_give(&th_s, NULL); (void)dsched_sem_give(&th_s, NULL); (void)dsched_sem_give(&th_s, NULL); }

static void test_three_any_tasks_woken_together_run_on_three_idle_cores(void)
{
    if (!(NC >= 4)) {
        return;
    }
    for (uint32_t seed = 1; seed <= 40; seed++) {
        sim_begin(seed, NULL);
        dsched_sem_init(&th_s, 9, 0);
        th_at[0] = th_at[1] = th_at[2] = 0;
        for (intptr_t i = 0; i < 3; i++) {
            sp("a", th_task, (void *)i, 5, DSCHED_FIFO, DSCHED_CORE_ANY);
        }
        sp("hog", ap_hog, NULL, 20, DSCHED_FIFO, LC);
        sim_at(2000, LC, th_give, NULL);
        sim_finish(1000000);
        for (unsigned i = 0; i < 3; i++) {
            CHECK(th_at[i] != 0u && th_at[i] <= 4000u);
        }
    }
}

/* ---- A demoted hard task woken from another core ends its demotion with its window ---- */

static uint64_t dw_got;
static dsched_sem_t dw_s;

static void dw_hard(void *a) { (void)a; sim_work(2500); (void)dsched_sem_take(&dw_s, DSCHED_FOREVER); sim_work(10); dw_got = sim_now(); }
static void dw_svc(void *a) { (void)a; dsched_sleep_until_us(3000); sim_work(2000000); }
static void dw_give(void *a) { (void)a; (void)dsched_sem_give(&dw_s, NULL); }

static void test_a_demoted_hard_task_woken_from_another_core_runs_again_when_its_window_ends(void)
{
    if (!(NC == 2)) {
        return;
    }
    for (unsigned from = 0; from < 2; from++) {
        sim_begin(1, NULL);
        dsched_sem_init(&dw_s, 1, 0);
        dw_got = 0;
        hard("hard", dw_hard, LC, 80, 2000, 10000);
        sp("svc", dw_svc, NULL, 5, DSCHED_FIFO, LC);
        sim_at(4000, from, dw_give, NULL);
        sim_finish(3000000);
        CHECK(dw_got != 0u && dw_got <= 11000u);
        if (dw_got > 11000u) {
            fprintf(stderr, "  window ends at 10 ms, the task ran at %.1f ms (woken from core %u)\n", (double)dw_got / 1e3, from);
        }
    }
}

/* ---- A demoted hard task resumed from another core is not left to wait for a core that never looks ---- */

static dsched_task_t *dr_hard;
static uint64_t dr_got;

static void dr_main(void *a) { (void)a; sim_work(2500); (void)dsched_task_suspend(NULL); sim_work(10); dr_got = sim_now(); }
static void dr_resume(void *a) { (void)a; dsched_task_resume(dr_hard); }

static void test_a_demoted_hard_task_resumed_from_another_core_runs_again_when_its_window_ends(void)
{
    if (!(NC == 2)) {
        return;
    }
    sim_begin(1, NULL);
    dr_got = 0;
    dr_hard = hard("hard", dr_main, LC, 80, 2000, 10000);
    sp("svc", dw_svc, NULL, 5, DSCHED_FIFO, LC);
    sim_at(4000, 0, dr_resume, NULL);
    sim_finish(3000000);
    CHECK(dr_got != 0u && dr_got <= 11000u);
}

/* ---- A demoted hard task queued with an inherited level, or blocked on a mutex, is promoted at its window end ---- */

static dsched_mutex_t dn_m;
static uint64_t dn_ran;

static void dn_hard(void *a) { (void)a; (void)dsched_mutex_lock(&dn_m, DSCHED_FOREVER); sim_work(2100); dn_ran = 0; sim_work(100); dn_ran = sim_now(); (void)dsched_mutex_unlock(&dn_m); }
static void dn_waiter(void *a) { (void)a; dsched_sleep_us(1000); (void)dsched_mutex_lock(&dn_m, DSCHED_FOREVER); }
static void dn_hog(void *a) { (void)a; dsched_sleep_until_us(2050); sim_work(1000000); }

static void test_a_demoted_hard_task_with_an_inherited_level_runs_again_when_its_window_ends(void)
{
    if (!(NC == 2)) {
        return;
    }
    sim_begin(1, NULL);
    dsched_mutex_init(&dn_m, false);
    dn_ran = 0;
    hard("hard", dn_hard, 0, 80, 2000, 10000);
    sp("w", dn_waiter, NULL, 10, DSCHED_FIFO, LC);
    sp("hog", dn_hog, NULL, 20, DSCHED_FIFO, 0);
    sim_finish(2000000);
    CHECK(dn_ran != 0u && dn_ran <= 11000u);
    if (dn_ran > 11000u) {
        fprintf(stderr, "  window ends at 10 ms, the task ran at %.1f ms\n", (double)dn_ran / 1e3);
    }
}

static dsched_mutex_t db_m;
static uint64_t db_got;
static dsched_task_t *db_hard, *db_low;

static void db_low_main(void *a) { (void)a; (void)dsched_mutex_lock(&db_m, DSCHED_FOREVER); dsched_sleep_until_us(3000); sim_work(500); (void)dsched_mutex_unlock(&db_m); }
static void db_mid(void *a) { (void)a; dsched_sleep_until_us(2900); sim_work(2000000); }
static void db_hard_main(void *a) { (void)a; dsched_sleep_until_us(100); sim_work(2400); (void)dsched_mutex_lock(&db_m, DSCHED_FOREVER); db_got = sim_now(); }

static void test_a_demoted_hard_task_blocked_on_a_mutex_raises_its_owner_when_its_window_ends(void)
{
    sim_begin(1, NULL);
    dsched_mutex_init(&db_m, false);
    db_got = 0;
    db_hard = hard("hard", db_hard_main, 0, 80, 2000, 10000);
    db_low = sp("low", db_low_main, NULL, DSCHED_LEVEL_ORDINARY, DSCHED_ORDINARY, 0);
    sp("mid", db_mid, NULL, 5, DSCHED_FIFO, 0);
    sim_finish(1000000);
    CHECK(db_got != 0u && db_got <= 12000u);
    if (db_got == 0u || db_got > 12000u) {
        fprintf(stderr, "  level %u, owner inherits %u, mutex got at %.1f ms\n", db_hard->level, db_low->inh, (double)db_got / 1e3);
    }
}

/* ---- A window that ends between a block and the switch leaves the wait list sorted and the owner raised ---- */

static dsched_mutex_t wb_m;
static dsched_task_t *wb_hard, *wb_own;
static int wb_off;

static void wb_own_main(void *a) { (void)a; (void)dsched_mutex_lock(&wb_m, DSCHED_FOREVER); dsched_sleep_us(100000); (void)dsched_mutex_unlock(&wb_m); }
static void wb_w(void *a) { (void)a; dsched_sleep_us(50); (void)dsched_mutex_lock(&wb_m, DSCHED_FOREVER); }
static void wb_hard_main(void *a)
{
    (void)a;
    sim_work(9900);
    if (sim_now() + (unsigned)wb_off < 10000u) {
        sim_work(10000u - sim_now() - (unsigned)wb_off);
    }
    (void)dsched_mutex_lock(&wb_m, DSCHED_FOREVER);
}

static void test_a_window_ending_inside_the_block_of_a_demoted_hard_task_keeps_the_wait_list_and_the_owner_right(void)
{
    unsigned bad = 0;
    for (uint32_t seed = 1; seed <= 36; seed++) {
        begin_cost(seed, NULL, 1);
        dsched_mutex_init(&wb_m, false);
        wb_own = sp("own", wb_own_main, NULL, 3, DSCHED_FIFO, LC);
        sp("w", wb_w, NULL, 4, DSCHED_FIFO, LC);
        wb_hard = hard("hard", wb_hard_main, 0, 80, 2000, 10000);
        wb_off = (int)(seed % 12u);
        sim_run_until(50000);
        CHECK(sim_violation() == NULL);
        if (wb_hard->level == 80u && wb_hard->state == DSCHED_ST_BLOCKED &&
            (wb_own->inh != wb_hard->level || dsched_waitq_first(&wb_m.wq) != wb_hard)) {
            bad++;
        }
    }
    CHECK_INT(bad, 0);
}

/* ---- A token handed to a waiter that is deleted before it runs stays in the count ---- */

static dsched_sem_t jt_s;
static dsched_task_t *jt_w;
static int jt_r;

static void jt_wait(void *a) { (void)a; (void)dsched_sem_take(&jt_s, DSCHED_FOREVER); spin_main(NULL); }
static void jt_ctl(void *a)
{
    (void)a;
    dsched_sleep_us(100);
    (void)dsched_sem_give(&jt_s, NULL);
    (void)dsched_task_delete(jt_w);
    sim_poison(jt_w);
    jt_r = dsched_sem_take(&jt_s, 1000);
}

static void test_a_token_given_to_a_waiter_that_is_then_deleted_is_not_lost(void)
{
    sim_begin(1, NULL);
    dsched_sem_init(&jt_s, 1, 0);
    jt_r = 99;
    jt_w = sp("w", jt_wait, NULL, 5, DSCHED_FIFO, 0);
    sp("ctl", jt_ctl, NULL, 10, DSCHED_FIFO, 0);
    sim_finish(100000);
    CHECK_INT(jt_r, 0);
}

/* ---- Event group: every waiter a set satisfies wakes, whatever it clears ---- */

static dsched_evgrp_t eg_g;
static int eg_n;

static void eg_w(void *a) { (void)a; if (dsched_evgrp_wait(&eg_g, 1, true, false, DSCHED_FOREVER, NULL) == 0) { eg_n++; } }
static void eg_set(void *a) { (void)a; dsched_sleep_us(100); (void)dsched_evgrp_set(&eg_g, 1, NULL); }

static void test_one_set_wakes_every_waiter_of_the_bit_that_clears_it(void)
{
    sim_begin(1, NULL);
    dsched_evgrp_init(&eg_g);
    eg_n = 0;
    sp("w0", eg_w, NULL, 10, DSCHED_FIFO, 0);
    sp("w1", eg_w, NULL, 10, DSCHED_FIFO, 0);
    sp("s", eg_set, NULL, 5, DSCHED_FIFO, 0);
    sim_finish(100000);
    CHECK_INT(eg_n, 2);
    CHECK_INT(dsched_evgrp_get(&eg_g), 0);
}

/* ---- A timer freed by its own callback is not written afterwards ---- */

static uint8_t fr_mem[128] __attribute__((aligned(16)));
static dsched_timer_t *fr_tm;

static void fr_cb(void *a) { (void)a; (void)dsched_timer_stop(fr_tm); memset(fr_mem, 0xDD, sizeof fr_mem); }
static void fr_main(void *a)
{
    (void)a;
    fr_tm = (dsched_timer_t *)(void *)fr_mem;
    dsched_timer_init(fr_tm, fr_cb, NULL);
    (void)dsched_timer_start(fr_tm, 100, 0);
    dsched_sleep_us(1000);
}

static dsched_task_t fr_svc;
static uint8_t fr_stack[SIM_STACK_BYTES] __attribute__((aligned(16)));

static void test_a_timer_that_frees_itself_in_its_callback_is_not_touched_again(void)
{
    sim_begin(1, NULL);
    CHECK_INT(dsched_service_start(&fr_svc, fr_stack, sizeof fr_stack, "svc"), 0);
    sp("g", fr_main, NULL, 10, DSCHED_FIFO, 0);
    sim_finish(2000);
    unsigned bad = 0;
    for (unsigned i = 0; i < sizeof(dsched_timer_t); i++) {
        bad += fr_mem[i] != 0xDDu;
    }
    CHECK_INT(bad, 0);
}

/* ---- Every word of the guard at the foot of a stack is read ---- */

static unsigned go_calls;
static unsigned go_word;

static bool go_hook(dsched_task_t *t) { (void)t; go_calls++; return true; }
static const dsched_hooks_t go_hooks = { .stack_overflow = go_hook };

static void go_body(void *a)
{
    (void)a;
    sim_work(50);
    dsched_current()->stack_base[go_word * 4u] = 0;
    dsched_sleep_us(100);
}

static void test_a_damage_to_any_one_guard_word_is_reported(void)
{
    for (go_word = 0; go_word < 4u; go_word++) {
        sim_begin(1, &go_hooks);
        go_calls = 0;
        sp("ovf", go_body, NULL, 10, DSCHED_FIFO, 0);
        sim_finish(5000);
        CHECK(go_calls >= 1u);
    }
}

/* ---- A core that may take only one task takes the highest one it can ---- */

static uint64_t ht_at[2];

static void ht_task(void *a) { ht_at[(intptr_t)a] = sim_now() + 1u; sim_work(5000000); }

static void test_an_idle_core_takes_the_highest_ready_task_of_the_other_queues(void)
{
    if (NC < 3) {
        return;
    }
    sim_begin(1, NULL);
    ht_at[0] = ht_at[1] = 0;
    for (unsigned c = 0; c + 1u < NC; c++) {
        sp("busy", spin_main, NULL, 30, DSCHED_FIFO, (int)c);
    }
    dsched_task_cfg_t cfg = cfg_of("low", ht_task, (void *)(intptr_t)0, 10, DSCHED_FIFO, 0);
    cfg.allowed = (uint8_t)((1u << NC) - 1u);
    CHECK(sim_spawn_cfg(&cfg) != NULL);
    cfg = cfg_of("high", ht_task, (void *)(intptr_t)1, 20, DSCHED_FIFO, 1);
    cfg.allowed = (uint8_t)((1u << NC) - 1u);
    CHECK(sim_spawn_cfg(&cfg) != NULL);
    sim_finish(1000);
    CHECK(ht_at[1] != 0u);
    CHECK(ht_at[0] == 0u);
}

/* ---- A chain deeper than the limit comes down the way it went up ---- */

static dsched_mutex_t ch_m[8];
static dsched_task_t *ch_t[8];

static void ch_link(void *a)
{
    int i = (int)(intptr_t)a;
    (void)dsched_mutex_lock(&ch_m[i], DSCHED_FOREVER);
    dsched_sleep_until_us(1000u * (unsigned)i);
    if (i < 6) {
        (void)dsched_mutex_lock(&ch_m[i + 1], DSCHED_FOREVER);
    } else {
        dsched_sleep_us(2000000);
    }
}
static void ch_high(void *a) { (void)a; dsched_sleep_until_us(500); (void)dsched_mutex_lock(&ch_m[1], 50000); }

static void test_a_chain_built_one_block_at_a_time_gives_back_the_level_when_the_waiter_leaves(void)
{
    sim_begin(1, NULL);
    for (int i = 0; i < 8; i++) {
        dsched_mutex_init(&ch_m[i], false);
    }
    for (int i = 1; i <= 6; i++) {
        ch_t[i] = sp("link", ch_link, (void *)(intptr_t)i, (uint8_t)(10 - i), DSCHED_FIFO, 0);
    }
    sp("high", ch_high, NULL, 150, DSCHED_FIFO, 0);
    sim_run_until(40000);
    sim_run_until(1000000);
    CHECK_INT(ch_t[6]->level, 9);
    CHECK_INT(ch_t[1]->level, 9);
}

/* ---- An equal woken from the other core starts its slice; an any task back home after a long stay elsewhere shares it ---- */

static dsched_sem_t rw_s;
static void rw_y(void *a) { (void)a; (void)dsched_sem_take(&rw_s, DSCHED_FOREVER); spin_main(NULL); }
static void rw_g(void *a) { (void)a; dsched_sleep_until_us(50000); (void)dsched_sem_give(&rw_s, NULL); }

static void test_an_equal_woken_from_the_other_core_beside_a_computing_round_robin_task_gets_its_share(void)
{
    if (NC < 2) {
        return;
    }
    sim_begin(1, NULL);
    dsched_sem_init(&rw_s, 1, 0);
    sp("x", spin_main, NULL, 5, DSCHED_RR, 1);
    dsched_task_t *y = sp("y", rw_y, NULL, 5, DSCHED_RR, 1);
    sp("g", rw_g, NULL, 10, DSCHED_FIFO, 0);
    sim_finish(5000000);
    CHECK(dsched_task_consumed_us(y) >= 1000000u);
}

static void gh_svc(void *a) { (void)a; dsched_sleep_until_us(100); sim_work(10000000); }
static void gh_own0(void *a) { (void)a; dsched_sleep_until_us(10000100); spin_main(NULL); }

static void test_an_any_ordinary_task_back_home_after_ten_seconds_elsewhere_shares_the_core(void)
{
    if (NC < 2) {
        return;
    }
    sim_begin(1, NULL);
    dsched_task_cfg_t c = cfg_of("any", spin_main, NULL, DSCHED_LEVEL_ORDINARY, DSCHED_ORDINARY, DSCHED_CORE_ANY);
    dsched_task_t *a = sim_spawn_cfg(&c);
    c = cfg_of("p", spin_main, NULL, DSCHED_LEVEL_ORDINARY, DSCHED_ORDINARY, 1);
    CHECK(sim_spawn_cfg(&c) != NULL);
    sp("svc", gh_svc, NULL, 5, DSCHED_FIFO, 1);
    sp("own0", gh_own0, NULL, 5, DSCHED_FIFO, 0);
    CHECK(a != NULL);
    sim_run_until(10000200);
    uint64_t before = dsched_task_consumed_us(a);
    sim_finish(14000000);
    CHECK(dsched_task_consumed_us(a) - before >= 1000000u);
}

/* ---- REVIEW-2: an interrupt wakes an any task and then a pinned higher one on the idle home core ---- */

static dsched_sem_t d3_xs, d3_ys;
static uint64_t d3_x_at;
static void d3_x(void *a) { (void)a; (void)dsched_sem_take(&d3_xs, DSCHED_FOREVER); d3_x_at = sim_now() + 1u; }
static void d3_y(void *a) { (void)a; (void)dsched_sem_take(&d3_ys, DSCHED_FOREVER); sim_work(3000000); }
static void d3_irq(void *a) { (void)a; (void)dsched_sem_give(&d3_xs, NULL); (void)dsched_sem_give(&d3_ys, NULL); }

static void test_an_any_task_woken_just_before_a_pinned_higher_one_runs_on_an_idle_core(void)
{
    if (NC < 2) {
        return;
    }
    for (uint32_t seed = 1; seed <= 40; seed++) {
        sim_begin(seed, NULL);
        dsched_sem_init(&d3_xs, 1, 0);
        dsched_sem_init(&d3_ys, 1, 0);
        d3_x_at = 0;
        sp("x", d3_x, NULL, 5, DSCHED_FIFO, DSCHED_CORE_ANY);
        sp("y", d3_y, NULL, 20, DSCHED_FIFO, (int)NC - 1);
        sim_at(2000, NC - 1u, d3_irq, NULL);
        sim_finish(1000000);
        CHECK(d3_x_at != 0u);
    }
}

/* ---- REVIEW-2: resume clamps what a long stop earned ---- */

static dsched_task_t *rs_a, *rs_b;
static void rs_c(void *a)
{
    (void)a;
    dsched_sleep_until_us(1000);
    (void)dsched_task_suspend(rs_a);
    dsched_sleep_until_us(10000000);
    dsched_task_resume(rs_a);
}

static void test_an_ordinary_task_resumed_after_ten_seconds_leaves_its_peer_a_fair_share(void)
{
    sim_begin(1, NULL);
    rs_a = sp("a", spin_main, NULL, DSCHED_LEVEL_ORDINARY, DSCHED_ORDINARY, 0);
    rs_b = sp("b", spin_main, NULL, DSCHED_LEVEL_ORDINARY, DSCHED_ORDINARY, 0);
    sp("c", rs_c, NULL, 30, DSCHED_FIFO, 0);
    sim_run_until(10000001);
    uint64_t before = dsched_task_consumed_us(rs_b);
    sim_finish(15000000);
    CHECK(dsched_task_consumed_us(rs_b) - before >= 1000000u);
    CHECK(dsched_task_consumed_us(rs_b) - before <= 4000000u);
}

/* ---- REVIEW-2: round-robin equals under a preemptor every 50 microseconds ---- */

static void sl_h(void *a)
{
    (void)a;
    uint64_t n = 0;
    for (;;) {
        n += 50;
        dsched_sleep_until_us(n);
        sim_work(5);
    }
}

static void test_round_robin_equals_both_run_under_a_preemptor_every_fifty_microseconds(void)
{
    sim_begin(1, NULL);
    dsched_task_t *x = sp("x", spin_main, NULL, 5, DSCHED_RR, 0);
    dsched_task_t *y = sp("y", spin_main, NULL, 5, DSCHED_RR, 0);
    sp("h", sl_h, NULL, 20, DSCHED_FIFO, 0);
    sim_finish(2000000);
    CHECK(dsched_task_consumed_us(x) >= 300000u);
    CHECK(dsched_task_consumed_us(y) >= 300000u);
}

int main(void)
{
    test_an_owner_waiting_in_the_ready_queue_runs_ahead_of_tasks_the_waiter_outranks();
    test_round_robin_equals_both_run_under_a_preemptor_faster_than_a_slice();
    test_round_robin_equals_both_run_under_a_preemptor_woken_by_interrupts();
    test_a_round_robin_task_preempted_by_a_sleeper_waking_goes_on_before_its_equal();
    test_a_round_robin_task_preempted_by_an_interrupt_waking_goes_on_before_its_equal();
    test_an_ordinary_task_with_sixty_seconds_of_history_answers_within_a_fraction_of_a_second();
    test_an_any_task_preempted_on_its_home_core_finishes_on_an_idle_one();
    test_two_any_tasks_woken_together_run_on_two_idle_cores();
    test_three_any_tasks_woken_together_run_on_three_idle_cores();
    test_a_demoted_hard_task_woken_from_another_core_runs_again_when_its_window_ends();
    test_a_demoted_hard_task_resumed_from_another_core_runs_again_when_its_window_ends();
    test_a_demoted_hard_task_with_an_inherited_level_runs_again_when_its_window_ends();
    test_a_demoted_hard_task_blocked_on_a_mutex_raises_its_owner_when_its_window_ends();
    test_a_window_ending_inside_the_block_of_a_demoted_hard_task_keeps_the_wait_list_and_the_owner_right();
    test_a_token_given_to_a_waiter_that_is_then_deleted_is_not_lost();
    test_one_set_wakes_every_waiter_of_the_bit_that_clears_it();
    test_a_timer_that_frees_itself_in_its_callback_is_not_touched_again();
    test_a_damage_to_any_one_guard_word_is_reported();
    test_an_any_task_woken_just_before_a_pinned_higher_one_runs_on_an_idle_core();
    test_an_ordinary_task_resumed_after_ten_seconds_leaves_its_peer_a_fair_share();
    test_round_robin_equals_both_run_under_a_preemptor_every_fifty_microseconds();
    test_an_equal_woken_from_the_other_core_beside_a_computing_round_robin_task_gets_its_share();
    test_an_any_ordinary_task_back_home_after_ten_seconds_elsewhere_shares_the_core();
    test_an_idle_core_takes_the_highest_ready_task_of_the_other_queues();
    test_a_chain_built_one_block_at_a_time_gives_back_the_level_when_the_waiter_leaves();
    return t_report("test_dsched_proof");
}
