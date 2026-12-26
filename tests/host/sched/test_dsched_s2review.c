/* Defects of the independent review of S2's files, each as a test that failed on the code it was found in:
 * a stop that returns before a callback starts anyway, an event group destroyed by the waiter its setter
 * just woke, clear_on_exit across waiters, a result handed to a waiter that is deleted or stopped before it
 * runs, a timer freed in its own callback, a chain that must still be lowered past the raise limit. */
#include "sched_s2.h"

#include <stdlib.h>

/* The simulator's chooser, biased toward one core so that the other core is slow to step: a race between
 * two cores shows up in a few seeds instead of none. */
static uint32_t br;
static unsigned bias_core;

static int bias(unsigned n, const sim_action_t *a, void *u)
{
    (void)u;
    br = br * 1103515245u + 12345u;
    unsigned r = (br >> 16) & 0x7fffu;
    if (r % 16u != 0u) {
        for (unsigned i = 0; i < n; i++) {
            if (a[i].core == bias_core) {
                return (int)i;
            }
        }
    }
    br = br * 1103515245u + 12345u;
    return (int)(((br >> 16) & 0x7fffu) % n);
}

static void begin_biased(uint32_t seed, unsigned core, bool service)
{
    sim_cfg_t k;
    memset(&k, 0, sizeof k);
    k.seed = seed;
    k.chooser = bias;
    br = seed * 7919u;
    bias_core = core;
    sim_reset(&k);
    if (service) {
        s2_service();
    }
}

static void spin(void *a)
{
    (void)a;
    for (;;) {
        sim_work(500);
    }
}

/* --- 3: a callback does not start once a stop has returned 0 ------------------------------------ */

static dsched_timer_t tt;
static bool t_stopped;
static int t_late, t_ran, t_busy, t_zero;

static void t_cb(void *a)
{
    (void)a;
    t_ran++;
    if (t_stopped) {
        t_late++;
    }
}

static void t_arm(void *a)
{
    (void)a;
    CHECK_INT(dsched_timer_start(&tt, 500, 0), 0);
}

static void t_ctl(void *a)
{
    (void)a;
    dsched_sleep_until_us(500);
    int r = dsched_timer_stop(&tt);
    if (r == 0) {
        t_stopped = true;
        t_zero++;
    } else {
        CHECK_INT(r, -DSCHED_EBUSY);
        t_busy++;
    }
}

static void test_a_callback_never_starts_after_stop_returned_zero(void)
{
    t_late = t_ran = t_busy = t_zero = 0;
    for (uint32_t seed = 1; seed <= 3000; seed++) {
        begin_biased(seed, seed % 2 == 0 ? 0u : LAST_CORE, true);
        t_stopped = false;
        dsched_timer_init(&tt, t_cb, NULL);
        s2_spawn("arm", t_arm, NULL, 30, LAST_CORE);
        s2_spawn("ctl", t_ctl, NULL, 10, 0);
        sim_run_until(3000);
        CHECK(sim_violation() == NULL);
    }
    CHECK_INT(t_late, 0);
    CHECK_INT(t_busy + t_zero, 3000);
}

/* A callback that is running on the service when another task stops its timer: -EBUSY, and it finishes. */
static dsched_timer_t rb_tm;
static int rb_r = 99, rb_done;

static void rb_cb(void *a)
{
    (void)a;
    sim_work(200);
    rb_done++;
}

static void rb_arm(void *a)
{
    (void)a;
    dsched_timer_init(&rb_tm, rb_cb, NULL);
    CHECK_INT(dsched_timer_start(&rb_tm, 100, 0), 0);
}

static void rb_ctl(void *a)
{
    (void)a;
    dsched_sleep_until_us(250);
    rb_r = dsched_timer_stop(&rb_tm);
}

static void test_a_stop_during_the_callback_says_it_is_running(void)
{
    for (uint32_t seed = 1; seed <= SEEDS; seed++) {
        rb_r = 99;
        rb_done = 0;
        s2_begin(seed);
        s2_spawn("arm", rb_arm, NULL, 10, 0);
        s2_spawn("ctl", rb_ctl, NULL, 50, LAST_CORE);
        sim_run_until(5000);
        CHECK_INT(rb_r, -DSCHED_EBUSY);
        CHECK_INT(rb_done, 1);
        CHECK(!dsched_timer_active(&rb_tm));
    }
}

/* A stop made by the callback itself, for its own periodic timer, returns 0 and ends the repeats. */
static int self_n;
static dsched_timer_t self_tm;
static int self_r = 99;

static void self_cb(void *a)
{
    (void)a;
    if (++self_n == 2) {
        self_r = dsched_timer_stop(&self_tm);
    }
}

static void self_arm(void *a)
{
    (void)a;
    dsched_timer_init(&self_tm, self_cb, NULL);
    CHECK_INT(dsched_timer_start(&self_tm, 100, 100), 0);
}

static void test_a_callback_stops_its_own_timer_with_zero(void)
{
    self_n = 0;
    self_r = 99;
    s2_begin(1);
    s2_spawn("a", self_arm, NULL, 10, 0);
    sim_run_until(5000);
    CHECK_INT(self_n, 2);
    CHECK_INT(self_r, 0);
}

/* A stop from an interrupt while the callback runs cannot wait: it says so. */
static int irq_r = 99;
static dsched_timer_t irq_tm;

static void irq_cb(void *a)
{
    (void)a;
    sim_work(500);
}

static void irq_stop(void *a)
{
    (void)a;
    irq_r = dsched_timer_stop(&irq_tm);
}

static void irq_arm(void *a)
{
    (void)a;
    dsched_timer_init(&irq_tm, irq_cb, NULL);
    CHECK_INT(dsched_timer_start(&irq_tm, 100, 0), 0);
}

static void test_a_stop_from_an_interrupt_during_the_callback_reports_it(void)
{
    irq_r = 99;
    s2_begin(1);
    s2_spawn("a", irq_arm, NULL, 10, 0);
    sim_at(300, LAST_CORE, irq_stop, NULL);
    sim_run_until(5000);
    CHECK_INT(irq_r, -DSCHED_EBUSY);
}

/* --- 13: nothing is written to a timer once its callback has started ------------------------------ */

static uint8_t gmem[sizeof(dsched_timer_t)] __attribute__((aligned(16)));
static dsched_timer_t *gt;

static void g_cb(void *a)
{
    (void)a;
    CHECK_INT(dsched_timer_stop(gt), 0);
    memset(gmem, 0xDD, sizeof gmem);
}

static void g_main(void *a)
{
    (void)a;
    gt = (dsched_timer_t *)(void *)gmem;
    dsched_timer_init(gt, g_cb, NULL);
    CHECK_INT(dsched_timer_start(gt, 100, 0), 0);
    dsched_sleep_us(1000);
}

static void test_a_timer_freed_in_its_own_callback_is_not_written_again(void)
{
    s2_begin(1);
    s2_spawn("g", g_main, NULL, 10, 0);
    sim_run_until(2000);
    unsigned changed = 0;
    for (unsigned i = 0; i < sizeof gmem; i++) {
        changed += gmem[i] != 0xDDu;
    }
    CHECK_INT(changed, 0);
}

/* --- 9: an event group destroyed by the waiter its setter just woke ---------------------------------- */

static uint8_t fmem[sizeof(dsched_evgrp_t)] __attribute__((aligned(16)));
static dsched_evgrp_t *fg;
static int f_ret;

static void f_wait(void *a)
{
    (void)a;
    f_ret = dsched_evgrp_wait(fg, 1, false, false, DSCHED_FOREVER, NULL);
    dsched_evgrp_deinit(fg);
    memset(fmem, 0xDD, sizeof fmem);
}

static void f_set(void *a)
{
    (void)a;
    dsched_sleep_us(100);
    CHECK_INT(dsched_evgrp_set(fg, 1, NULL), 0);
}

static void test_the_setter_touches_nothing_after_the_last_wake(void)
{
    for (uint32_t seed = 1; seed <= 300; seed++) {
        begin_biased(seed, LAST_CORE, false);
        fg = (dsched_evgrp_t *)(void *)fmem;
        dsched_evgrp_init(fg);
        f_ret = 99;
        s2_spawn("w", f_wait, NULL, 10, LAST_CORE);
        s2_spawn("set", f_set, NULL, 10, 0);
        sim_run_until(1000);
        CHECK(sim_violation() == NULL);
        CHECK_INT(f_ret, 0);
        unsigned changed = 0;
        for (unsigned i = 0; i < sizeof fmem; i++) {
            changed += fmem[i] != 0xDDu;
        }
        CHECK_INT(changed, 0);
    }
}

/* --- 10: every waiter is judged on the same bits, then the bits are cleared -------------------------- */

static dsched_evgrp_t hg;
static int h_n, h_ret[3];
static uint32_t h_seen[3];

static void h_w(void *a)
{
    int i = (int)(intptr_t)a;
    h_ret[i] = dsched_evgrp_wait(&hg, 1, true, false, DSCHED_FOREVER, &h_seen[i]);
    h_n++;
}

static void h_s(void *a)
{
    (void)a;
    dsched_sleep_us(100);
    CHECK_INT(dsched_evgrp_set(&hg, 1, NULL), 0);
}

static void test_clear_on_exit_wakes_every_waiter_of_the_bit(void)
{
    for (uint32_t seed = 1; seed <= SEEDS; seed++) {
        s2_begin(seed);
        dsched_evgrp_init(&hg);
        h_n = 0;
        for (int i = 0; i < 3; i++) {
            h_ret[i] = 99;
            h_seen[i] = 0;
            s2_spawn("w", h_w, (void *)(intptr_t)i, 10, i % NC);
        }
        s2_spawn("s", h_s, NULL, 5, 0);
        sim_run_until(100000);
        CHECK_INT(h_n, 3);
        for (int i = 0; i < 3; i++) {
            CHECK_INT(h_ret[i], 0);
            CHECK_INT(h_seen[i], 1);
        }
        CHECK_INT(dsched_evgrp_get(&hg), 0);
    }
}

/* A waiter that is not satisfied by the set keeps waiting, and a clearing one does not take its bits. */
static dsched_evgrp_t kg;
static int k_ret[2];
static uint32_t k_seen[2];

static void k_w(void *a)
{
    int i = (int)(intptr_t)a;
    k_ret[i] = dsched_evgrp_wait(&kg, i == 0 ? 1u : 6u, i == 0, i == 1, 3000, &k_seen[i]);
}

static void k_s(void *a)
{
    (void)a;
    dsched_sleep_us(100);
    CHECK_INT(dsched_evgrp_set(&kg, 3, NULL), 0);
}

static void test_a_waiter_the_set_does_not_satisfy_keeps_waiting(void)
{
    for (uint32_t seed = 1; seed <= SEEDS; seed++) {
        s2_begin(seed);
        dsched_evgrp_init(&kg);
        k_ret[0] = k_ret[1] = 99;
        s2_spawn("w0", k_w, (void *)(intptr_t)0, 10, 0);
        s2_spawn("w1", k_w, (void *)(intptr_t)1, 10, LAST_CORE);
        s2_spawn("s", k_s, NULL, 5, 0);
        sim_run_until(100000);
        CHECK_INT(k_ret[0], 0);
        CHECK_INT(k_seen[0], 3);
        CHECK_INT(k_ret[1], -DSCHED_ETIMEDOUT);
        CHECK_INT(dsched_evgrp_get(&kg), 2);
    }
}

/* An event group destroyed with waiters wakes them, as FreeRTOS does: they return a timeout with no bits. */
static dsched_evgrp_t dg;
static int d_ret[2];
static uint32_t d_seen[2];

static void d_w(void *a)
{
    int i = (int)(intptr_t)a;
    d_ret[i] = dsched_evgrp_wait(&dg, 1, false, false, DSCHED_FOREVER, &d_seen[i]);
}

static void d_kill(void *a)
{
    (void)a;
    dsched_sleep_us(100);
    dsched_evgrp_deinit(&dg);
    memset(&dg, 0xDD, sizeof dg);
}

static void test_destroying_an_event_group_wakes_its_waiters(void)
{
    for (uint32_t seed = 1; seed <= SEEDS; seed++) {
        s2_begin(seed);
        dsched_evgrp_init(&dg);
        d_ret[0] = d_ret[1] = 99;
        d_seen[0] = d_seen[1] = 7;
        s2_spawn("w0", d_w, (void *)(intptr_t)0, 10, 0);
        s2_spawn("w1", d_w, (void *)(intptr_t)1, 12, LAST_CORE);
        s2_spawn("k", d_kill, NULL, 5, 0);
        sim_run_until(100000);
        CHECK(sim_violation() == NULL);
        for (int i = 0; i < 2; i++) {
            CHECK_INT(d_ret[i], -DSCHED_ETIMEDOUT);
            CHECK_INT(d_seen[i], 0);
        }
    }
}

/* --- minor: the raise limit does not stop a level from going down ---------------------------------- */

static dsched_mutex_t mm[8];
static dsched_task_t *mt[8];

static void m_t(void *a)
{
    int i = (int)(intptr_t)a;
    CHECK_INT(dsched_mutex_lock(&mm[i], DSCHED_FOREVER), 0);
    dsched_sleep_until_us(1000u * (unsigned)i);
    if (i < 6) {
        (void)dsched_mutex_lock(&mm[i + 1], DSCHED_FOREVER);
    } else {
        dsched_sleep_us(2000000);
    }
}

static void m_hi(void *a)
{
    (void)a;
    dsched_sleep_until_us(500);
    CHECK_INT(dsched_mutex_lock(&mm[1], 50000), -DSCHED_ETIMEDOUT);
}

static void test_a_level_goes_down_past_the_raise_limit(void)
{
    s2_begin(1);
    for (int i = 0; i < 8; i++) {
        dsched_mutex_init(&mm[i], false);
    }
    for (int i = 1; i <= 6; i++) {
        mt[i] = s2_spawn("m", m_t, (void *)(intptr_t)i, (uint8_t)(10 - i), 0);
    }
    s2_spawn("hi", m_hi, NULL, 150, 0);
    sim_run_until(40000);
    sim_run_until(1000000);
    /* the waiter at level 150 is gone; the first task of the chain, level 9, still waits on the rest */
    for (int i = 1; i <= 6; i++) {
        CHECK_INT(mt[i]->level, 9);
    }
}

/* --- 12: a result handed to a waiter that is deleted or stopped before it runs ----------------------- */

static dsched_sem_t js;
static dsched_task_t *jt;
static int j_r;

static void j_wait(void *a)
{
    (void)a;
    (void)dsched_sem_take(&js, DSCHED_FOREVER);
    spin(NULL);
}

static void j_ctl(void *a)
{
    (void)a;
    dsched_sleep_us(100);
    CHECK_INT(dsched_sem_give(&js, NULL), 0);
    CHECK_INT(dsched_task_delete(jt), 0);
    sim_poison(jt);
    j_r = dsched_sem_take(&js, 1000);
}

static void test_a_token_for_a_deleted_waiter_stays_in_the_semaphore(void)
{
    s2_begin(1);
    dsched_sem_init(&js, 1, 0);
    j_r = 99;
    jt = s2_spawn("w", j_wait, NULL, 5, 0);
    s2_spawn("ctl", j_ctl, NULL, 10, 0);
    sim_run_until(100000);
    CHECK_INT(j_r, 0);
}

/* The token goes to the next waiter when there is one. */
static dsched_task_t *j2_victim;
static int j2_got[2];

static void j2_w(void *a)
{
    int i = (int)(intptr_t)a;
    j2_got[i] = dsched_sem_take(&js, 5000);
    spin(NULL);
}

static void j2_ctl(void *a)
{
    (void)a;
    dsched_sleep_us(100);
    CHECK_INT(dsched_sem_give(&js, NULL), 0);
    CHECK_INT(dsched_task_delete(j2_victim), 0);
    sim_poison(j2_victim);
}

static void test_a_token_for_a_deleted_waiter_goes_to_the_next_waiter(void)
{
    for (uint32_t seed = 1; seed <= SEEDS; seed++) {
        s2_begin(seed);
        dsched_sem_init(&js, 1, 0);
        j2_got[0] = j2_got[1] = 99;
        j2_victim = s2_spawn("v", j2_w, (void *)(intptr_t)0, 9, 0);
        s2_spawn("n", j2_w, (void *)(intptr_t)1, 8, LAST_CORE);
        s2_spawn("ctl", j2_ctl, NULL, 10, 0);
        sim_run_until(100000);
        CHECK_INT(j2_got[1], 0);
    }
}

/* The same for a waiter that is stopped: the token is back in the object, and it asks again when resumed. */
static dsched_task_t *js_victim;
static int js_got, js_other;
static uint64_t js_got_at;

static void js_w(void *a)
{
    (void)a;
    js_got = dsched_sem_take(&js, DSCHED_FOREVER);
    js_got_at = sim_now();
}

static void js_ctl(void *a)
{
    (void)a;
    dsched_sleep_us(100);
    CHECK_INT(dsched_sem_give(&js, NULL), 0);
    CHECK_INT(dsched_task_suspend(js_victim), 0);
    js_other = dsched_sem_take(&js, 0);
    dsched_sleep_us(500);
    dsched_task_resume(js_victim);
    CHECK_INT(dsched_sem_give(&js, NULL), 0);
}

static void test_a_token_for_a_stopped_waiter_is_back_in_the_semaphore(void)
{
    for (uint32_t seed = 1; seed <= SEEDS; seed++) {
        s2_begin(seed);
        dsched_sem_init(&js, 1, 0);
        js_got = js_other = 99;
        js_got_at = 0;
        js_victim = s2_spawn("v", js_w, NULL, 9, 0);
        s2_spawn("ctl", js_ctl, NULL, 10, LAST_CORE);
        sim_run_until(100000);
        CHECK_INT(js_other, 0);
        CHECK_INT(js_got, 0);
    }
}

/* A mutex handed to a waiter that is deleted before it runs is released, to the next waiter when there is one. */
static dsched_mutex_t jm;
static dsched_task_t *jm_victim;
static int jm_next, jm_after;

static void jm_owner(void *a)
{
    (void)a;
    CHECK_INT(dsched_mutex_lock(&jm, DSCHED_FOREVER), 0);
    dsched_sleep_us(200);
    CHECK_INT(dsched_mutex_unlock(&jm), 0);
    CHECK_INT(dsched_task_delete(jm_victim), 0);
    sim_poison(jm_victim);
    dsched_sleep_us(100);
    jm_after = dsched_mutex_lock(&jm, 0);
    if (jm_after == 0) {
        CHECK_INT(dsched_mutex_unlock(&jm), 0);
    }
}

static void jm_w(void *a)
{
    int next = (int)(intptr_t)a;
    dsched_sleep_us(50);
    int r = dsched_mutex_lock(&jm, next ? 2000 : DSCHED_FOREVER);
    if (next) {
        jm_next = r;
        if (r == 0) {
            CHECK_INT(dsched_mutex_unlock(&jm), 0);
        }
    }
    spin(NULL);
}

static void test_a_mutex_for_a_deleted_waiter_is_released(void)
{
    for (uint32_t seed = 1; seed <= SEEDS; seed++) {
        s2_begin(seed);
        dsched_mutex_init(&jm, false);
        jm_next = jm_after = 99;
        s2_spawn("o", jm_owner, NULL, 20, 0);
        jm_victim = s2_spawn("v", jm_w, (void *)(intptr_t)0, 12, LAST_CORE);
        s2_spawn("n", jm_w, (void *)(intptr_t)1, 11, LAST_CORE);
        sim_run_until(100000);
        CHECK_INT(jm_next, 0);
        CHECK_INT(jm_after, 0);
        CHECK(jm.depth == 0 && jm.owner == NULL);
    }
}

/* A receiver woken for an item and deleted before it runs: the next receiver gets the item. */
static dsched_queue_t jq;
static uint32_t jq_buf[2];
static dsched_task_t *jq_victim;
static int jq_got;

static void jq_rx(void *a)
{
    int next = (int)(intptr_t)a;
    uint32_t v = 0;
    int r = dsched_queue_receive(&jq, &v, next ? 5000 : DSCHED_FOREVER);
    if (next) {
        jq_got = r == 0 ? (int)v : -1;
    }
    spin(NULL);
}

static void jq_ctl(void *a)
{
    (void)a;
    dsched_sleep_us(100);
    uint32_t v = 42;
    CHECK_INT(dsched_queue_send(&jq, &v, false, 0, NULL), 0);
    CHECK_INT(dsched_task_delete(jq_victim), 0);
    sim_poison(jq_victim);
}

static void test_a_wake_for_a_deleted_receiver_goes_to_the_next_receiver(void)
{
    for (uint32_t seed = 1; seed <= SEEDS; seed++) {
        s2_begin(seed);
        CHECK_INT(dsched_queue_init(&jq, jq_buf, sizeof jq_buf[0], 2), 0);
        jq_got = 99;
        jq_victim = s2_spawn("v", jq_rx, (void *)(intptr_t)0, 9, 0);
        s2_spawn("n", jq_rx, (void *)(intptr_t)1, 8, LAST_CORE);
        s2_spawn("ctl", jq_ctl, NULL, 10, 0);
        sim_run_until(100000);
        CHECK_INT(jq_got, 42);
    }
}

int main(void)
{
    test_a_callback_never_starts_after_stop_returned_zero();
    test_a_stop_during_the_callback_says_it_is_running();
    test_a_callback_stops_its_own_timer_with_zero();
    test_a_stop_from_an_interrupt_during_the_callback_reports_it();
    test_a_timer_freed_in_its_own_callback_is_not_written_again();
    test_the_setter_touches_nothing_after_the_last_wake();
    test_clear_on_exit_wakes_every_waiter_of_the_bit();
    test_a_waiter_the_set_does_not_satisfy_keeps_waiting();
    test_destroying_an_event_group_wakes_its_waiters();
    test_a_level_goes_down_past_the_raise_limit();
    test_a_token_for_a_deleted_waiter_stays_in_the_semaphore();
    test_a_token_for_a_deleted_waiter_goes_to_the_next_waiter();
    test_a_token_for_a_stopped_waiter_is_back_in_the_semaphore();
    test_a_mutex_for_a_deleted_waiter_is_released();
    test_a_wake_for_a_deleted_receiver_goes_to_the_next_receiver();
    return t_report("test_dsched_s2review");
}
