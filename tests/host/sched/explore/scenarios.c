/*
 * scenarios.c — the 15 scenarios of AC17. Each is small on purpose: a handful of tasks and one race.
 * Task code touches scheduler objects only through the public calls; the scenario state G is the
 * test's own and is read by final() after the run.
 */
#include <stdio.h>
#include <string.h>

#include "explore.h"

#define NC DSCHED_SIM_CORES
#define C1 (NC > 1 ? 1 : 0)
#define E_TIMEOUT (-DSCHED_ETIMEDOUT)

static dsched_task_t *spawn(const char *n, void (*fn)(void *), void *a, uint8_t lv, int core)
{
    dsched_task_t *t = sim_spawn(n, fn, a, lv, DSCHED_FIFO, core);
    if (t == NULL) {
        sim_report("scenario: sim_spawn refused a task");
    }
    return t;
}

static dsched_task_t *own_task(void **stack_out)
{
    void *stack = ex_obj(SIM_STACK_BYTES);
    *stack_out = stack;
    return ex_obj(sizeof(dsched_task_t));
}

/* ------------------------------------------------------------------------------------------ 1 */

static struct { dsched_sem_t *s; int got; int r; } g1;

static void s1_taker(void *a) { (void)a; g1.r = dsched_sem_take(g1.s, DSCHED_FOREVER); g1.got++; }
static void s1_giver(void *a) { (void)a; (void)dsched_sem_give(g1.s, NULL); }

static void s1_setup(void)
{
    memset(&g1, 0, sizeof g1);
    g1.s = ex_obj(sizeof *g1.s);
    dsched_sem_init(g1.s, 4, 0);
    spawn("taker", s1_taker, NULL, 10, 0);
    spawn("giver", s1_giver, NULL, 12, C1);
}

static const char *s1_final(void)
{
    if (g1.got != 1 || g1.r != 0) {
        return "the taker did not get the semaphore exactly once";
    }
    if (g1.s->count != 0u || !dsched_waitq_empty(&g1.s->wq)) {
        return "the semaphore is not empty after one give and one take";
    }
    return NULL;
}

/* ------------------------------------------------------------------------------------------ 2 */

static struct { dsched_sem_t *s; int r; bool done; } g2;

static void s2_taker(void *a) { (void)a; g2.r = dsched_sem_take(g2.s, 1000); g2.done = true; }
static void s2_giver(void *a) { (void)a; dsched_sleep_us(1000); (void)dsched_sem_give(g2.s, NULL); }

static void s2_setup(void)
{
    memset(&g2, 0, sizeof g2);
    g2.s = ex_obj(sizeof *g2.s);
    dsched_sem_init(g2.s, 4, 0);
    spawn("taker", s2_taker, NULL, 10, 0);
    spawn("giver", s2_giver, NULL, 12, C1);
}

static const char *s2_final(void)
{
    if (!g2.done) {
        return "the taker never came back";
    }
    if (g2.r == 0 && g2.s->count != 0u) {
        return "the taker got the semaphore and the count is still 1";
    }
    if (g2.r == E_TIMEOUT && g2.s->count != 1u) {
        return "the taker timed out and the give was lost";
    }
    if (g2.r != 0 && g2.r != E_TIMEOUT) {
        return "the taker returned an unknown code";
    }
    return NULL;
}

/* ------------------------------------------------------------------------------------------ 3 */

static struct { dsched_sem_t *s; int got; } g3;

static void s3_taker(void *a) { (void)a; (void)dsched_sem_take(g3.s, DSCHED_FOREVER); g3.got++; }
static void s3_isr(void *a) { (void)a; (void)dsched_sem_give(g3.s, NULL); }

static void s3_setup(void)
{
    memset(&g3, 0, sizeof g3);
    g3.s = ex_obj(sizeof *g3.s);
    dsched_sem_init(g3.s, 4, 0);
    spawn("taker", s3_taker, NULL, 10, C1);
    sim_irq(C1, s3_isr, NULL);
}

static const char *s3_final(void)
{
    return g3.got == 1 && g3.s->count == 0u ? NULL : "the interrupt's give was lost or counted twice";
}

/* ------------------------------------------------------------------------------------------ 4 */

static struct { dsched_sem_t *s; int got; } g4;

static void s4_taker(void *a) { (void)a; (void)dsched_sem_take(g4.s, DSCHED_FOREVER); g4.got++; }
static void s4_giver(void *a) { (void)a; (void)dsched_sem_give(g4.s, NULL); }

static void s4_setup(void)
{
    memset(&g4, 0, sizeof g4);
    g4.s = ex_obj(sizeof *g4.s);
    dsched_sem_init(g4.s, 4, 0);
    spawn("take1", s4_taker, NULL, 10, 0);
    spawn("take2", s4_taker, NULL, 12, C1);
    spawn("give1", s4_giver, NULL, 11, 0);
    spawn("give2", s4_giver, NULL, 11, C1);
}

static const char *s4_final(void)
{
    return g4.got == 2 && g4.s->count == 0u ? NULL : "two gives did not satisfy two takes";
}

/* ------------------------------------------------------------------------------------------ 5 */

static struct { dsched_sem_t *s; dsched_task_t *v; int got; int r; bool frozen, bad; } g5;

static void s5_victim(void *a)
{
    (void)a;
    g5.r = dsched_sem_take(g5.s, DSCHED_FOREVER);
    if (g5.frozen) {
        g5.bad = true;
    }
    g5.got++;
}
static void s5_ctl(void *a)
{
    (void)a;
    (void)dsched_task_suspend(g5.v);
    g5.frozen = true;
    (void)dsched_sem_give(g5.s, NULL);
    sim_work(50);
    g5.frozen = false;
    dsched_task_resume(g5.v);
}
static void s5_giver(void *a) { (void)a; (void)dsched_sem_give(g5.s, NULL); }

static void s5_setup(void)
{
    memset(&g5, 0, sizeof g5);
    g5.s = ex_obj(sizeof *g5.s);
    dsched_sem_init(g5.s, 4, 0);
    g5.v = spawn("victim", s5_victim, NULL, 10, C1);
    spawn("ctl", s5_ctl, NULL, 12, 0);
    spawn("giver", s5_giver, NULL, 11, 0);
}

static const char *s5_final(void)
{
    if (g5.bad) {
        return "a suspended task ran";
    }
    if (g5.got != 1 || g5.r != 0) {
        return "the suspended and resumed task did not take the count exactly once";
    }
    return g5.s->count == 1u ? NULL : "two gives and one take must leave one in the count";
}

/* ------------------------------------------------------------------------------------------ 6 */

static struct { dsched_sem_t *s; dsched_task_t *a, *b, *c; int killed; bool gone[3]; } g6;

static void s6_spin(void *x) { (void)x; for (;;) { sim_work(400); } }
static void s6_blocked(void *x) { (void)x; (void)dsched_sem_take(g6.s, DSCHED_FOREVER); for (;;) { sim_work(400); } }
static void s6_timing(void *x) { (void)x; (void)dsched_sem_take(g6.s, 600); for (;;) { sim_work(400); } }
static void s6_killer(void *x)
{
    (void)x;
    dsched_sleep_us(300);
    dsched_task_t *v[3] = { g6.a, g6.b, g6.c };
    for (int i = 0; i < 3; i++) {
        if (dsched_task_delete(v[i]) == 0) {
            sim_poison(v[i]);
            g6.gone[i] = true;
            g6.killed++;
        }
        if (i == 1) {
            dsched_sleep_us(300);
        }
    }
}

static void s6_setup(void)
{
    memset(&g6, 0, sizeof g6);
    g6.s = ex_obj(sizeof *g6.s);
    dsched_sem_init(g6.s, 4, 0);
    g6.a = spawn("running", s6_spin, NULL, 10, C1);
    g6.b = spawn("blocked", s6_blocked, NULL, 10, 0);
    g6.c = spawn("timing", s6_timing, NULL, 10, C1);
    spawn("killer", s6_killer, NULL, 20, 0);
}

static const char *s6_final(void)
{
    return g6.killed == 3 && dsched_waitq_empty(&g6.s->wq) ? NULL : "a task was not deleted or still waits on the semaphore";
}

/* ------------------------------------------------------------------------------------------ 7 */

static struct { int ran; int dead; dsched_task_t *t; void *stack; dsched_task_cfg_t cfg; dsched_task_t *svc; } g7;

static void s7_body(void *x) { (void)x; g7.ran++; }

static void s7_dead(dsched_task_t *t)
{
    if (t != g7.t) {
        return;
    }
    g7.dead++;
    if (g7.dead < 3) {
        ex_unguarded_begin();
        (void)dsched_task_init(t, &g7.cfg);
        ex_unguarded_end();
    }
}

static const dsched_hooks_t s7_hooks = { .task_dead = s7_dead };

static void s7_setup(void)
{
    memset(&g7, 0, sizeof g7);
    g7.t = own_task(&g7.stack);
    g7.svc = ex_obj(sizeof(dsched_task_t));
    memset(&g7.cfg, 0, sizeof g7.cfg);
    g7.cfg.name = "short";
    g7.cfg.entry = s7_body;
    g7.cfg.stack = g7.stack;
    g7.cfg.stack_size = SIM_STACK_BYTES;
    g7.cfg.level = 10;
    g7.cfg.policy = DSCHED_FIFO;
    g7.cfg.core = C1;
    if (dsched_service_start(g7.svc, ex_obj(SIM_STACK_BYTES), SIM_STACK_BYTES, "svc") != 0 || dsched_task_init(g7.t, &g7.cfg) != 0) {
        sim_report("scenario: could not start the service or the first task");
    }
}

static const char *s7_final(void)
{
    return g7.ran == 3 && g7.dead == 3 ? NULL : "a task that ended itself did not run and come back exactly three times";
}

/* ------------------------------------------------------------------------------------------ 8 */

static struct { dsched_mutex_t *m; dsched_task_t *low; int hr; bool hdone, ldone; } g8;

static void s8_low(void *x)
{
    (void)x;
    (void)dsched_mutex_lock(g8.m, DSCHED_FOREVER);
    sim_work(500);
    dsched_sleep_us(1500);
    (void)dsched_mutex_unlock(g8.m);
    g8.ldone = true;
}
static void s8_high(void *x)
{
    (void)x;
    dsched_sleep_us(10);
    g8.hr = dsched_mutex_lock(g8.m, 2000);
    if (g8.hr == 0) {
        (void)dsched_mutex_unlock(g8.m);
    }
    g8.hdone = true;
}

static void s8_setup(void)
{
    memset(&g8, 0, sizeof g8);
    g8.m = ex_obj(sizeof *g8.m);
    dsched_mutex_init(g8.m, false);
    g8.low = spawn("low", s8_low, NULL, 5, 0);
    spawn("high", s8_high, NULL, 20, C1);
}

static const char *s8_final(void)
{
    if (!g8.hdone || !g8.ldone) {
        return "the owner or the waiter never finished";
    }
    if (g8.hr != 0 && g8.hr != E_TIMEOUT) {
        return "the waiter returned an unknown code";
    }
    if (g8.m->owner != NULL || g8.low->inh != 0u) {
        return "the mutex has an owner, or the owner kept an inherited level, after both finished";
    }
    return NULL;
}

/* ------------------------------------------------------------------------------------------ 9 */

static struct { dsched_mutex_t *m1, *m2; int done; } g9;

static void s9_a(void *x)
{
    (void)x;
    (void)dsched_mutex_lock(g9.m1, DSCHED_FOREVER);
    sim_work(300);
    (void)dsched_mutex_unlock(g9.m1);
    g9.done++;
}
static void s9_b(void *x)
{
    (void)x;
    (void)dsched_mutex_lock(g9.m2, DSCHED_FOREVER);
    dsched_sleep_us(20);
    (void)dsched_mutex_lock(g9.m1, DSCHED_FOREVER);
    (void)dsched_mutex_unlock(g9.m1);
    (void)dsched_mutex_unlock(g9.m2);
    g9.done++;
}
static void s9_c(void *x)
{
    (void)x;
    dsched_sleep_us(60);
    (void)dsched_mutex_lock(g9.m2, DSCHED_FOREVER);
    (void)dsched_mutex_unlock(g9.m2);
    g9.done++;
}

static void s9_setup(void)
{
    memset(&g9, 0, sizeof g9);
    g9.m1 = ex_obj(sizeof *g9.m1);
    g9.m2 = ex_obj(sizeof *g9.m2);
    dsched_mutex_init(g9.m1, false);
    dsched_mutex_init(g9.m2, false);
    spawn("a", s9_a, NULL, 5, 0);
    spawn("b", s9_b, NULL, 10, C1);
    spawn("c", s9_c, NULL, 20, 0);
}

static const char *s9_final(void)
{
    return g9.done == 3 && g9.m1->owner == NULL && g9.m2->owner == NULL ? NULL : "the chain of two mutexes did not unwind";
}

/* ----------------------------------------------------------------------------------------- 10 */

static struct { int xran; int hran; int yran; } g10;

static void s10_x(void *x) { (void)x; g10.xran++; sim_work(30); }
static void s10_y(void *x) { (void)x; g10.yran++; sim_work(30); }
static void s10_home(void *x) { (void)x; g10.hran++; sim_work(100); dsched_sleep_us(50); sim_work(100); }

static void s10_setup(void)
{
    memset(&g10, 0, sizeof g10);
    spawn("home", s10_home, NULL, 15, NC - 1);
    dsched_task_cfg_t c;
    memset(&c, 0, sizeof c);
    c.name = "any";
    c.entry = s10_x;
    c.level = 10;
    c.policy = DSCHED_FIFO;
    c.core = DSCHED_CORE_ANY;
    c.role = DSCHED_ROLE_APP;
    if (sim_spawn_cfg(&c) == NULL) {
        sim_report("scenario: no task for steal");
    }
    c.name = "pinned";
    c.entry = s10_y;
    c.level = 11;
    c.allowed = (uint8_t)(1u << (NC - 1));
    if (sim_spawn_cfg(&c) == NULL) {
        sim_report("scenario: no pinned task");
    }
}

static const char *s10_final(void)
{
    return g10.xran == 1 && g10.hran == 1 && g10.yran == 1 ? NULL : "a task marked ANY ran twice, or never";
}

/* ----------------------------------------------------------------------------------------- 11 */

static struct { dsched_sem_t *s; int got; } g11;

static void s11_taker(void *x) { (void)x; (void)dsched_sem_take(g11.s, DSCHED_FOREVER); g11.got++; }
static void s11_giver(void *x) { (void)x; sim_work(5); (void)dsched_sem_give(g11.s, NULL); }

static void s11_setup(void)
{
    memset(&g11, 0, sizeof g11);
    g11.s = ex_obj(sizeof *g11.s);
    dsched_sem_init(g11.s, 4, 0);
    spawn("taker", s11_taker, NULL, 10, C1);
    spawn("giver", s11_giver, NULL, 12, 0);
}

static const char *s11_final(void)
{
    return g11.got == 1 ? NULL : "the taker on a core that goes idle never woke";
}

/* ----------------------------------------------------------------------------------------- 12 */

static struct { dsched_timer_t *tm; dsched_task_t *svc; int fired, late, restarted; bool stopped; } g12;

static void s12_cb(void *x)
{
    (void)x;
    if (g12.stopped && g12.restarted == 0) {
        g12.late++;
    }
    g12.fired++;
}
static void s12_ctl(void *x)
{
    (void)x;
    (void)dsched_timer_start(g12.tm, 500, 0);
    dsched_sleep_us(500);
    (void)dsched_timer_stop(g12.tm);
    g12.stopped = true;
    dsched_sleep_us(500);
    int before = g12.fired;
    g12.restarted = 1;
    (void)dsched_timer_start(g12.tm, 300, 0);
    dsched_sleep_us(800);
    if (g12.fired != before + 1) {
        g12.late += 100;
    }
}

static void s12_setup(void)
{
    memset(&g12, 0, sizeof g12);
    g12.tm = ex_obj(sizeof *g12.tm);
    g12.svc = ex_obj(sizeof(dsched_task_t));
    dsched_timer_init(g12.tm, s12_cb, NULL);
    if (dsched_service_start(g12.svc, ex_obj(SIM_STACK_BYTES), SIM_STACK_BYTES, "svc") != 0) {
        sim_report("scenario: no service");
    }
    spawn("ctl", s12_ctl, NULL, 10, C1);
}

static const char *s12_final(void)
{
    return g12.late == 0 && g12.stopped ? NULL : "a stopped timer fired afterwards, or the restarted one did not fire once";
}

/* ----------------------------------------------------------------------------------------- 13 */

static struct { dsched_mutex_t *m; dsched_sem_t *s; dsched_task_t *h; int rounds; int ord; } g13;

static void s13_hard(void *x)
{
    (void)x;
    for (int i = 0; i < 6; i++) {
        (void)dsched_mutex_lock(g13.m, DSCHED_FOREVER);
        sim_work(400);
        (void)dsched_mutex_unlock(g13.m);
        (void)dsched_sem_take(g13.s, 300);
        g13.rounds++;
    }
}
static void s13_ord(void *x) { (void)x; for (int i = 0; i < 200; i++) { sim_work(100); g13.ord++; } }
static void s13_poke(void *x)
{
    (void)x;
    for (int i = 0; i < 6; i++) {
        dsched_sleep_us(450);
        (void)dsched_sem_give(g13.s, NULL);
    }
}

static void s13_setup(void)
{
    memset(&g13, 0, sizeof g13);
    g13.m = ex_obj(sizeof *g13.m);
    g13.s = ex_obj(sizeof *g13.s);
    dsched_mutex_init(g13.m, false);
    dsched_sem_init(g13.s, 8, 0);
    dsched_task_cfg_t c;
    memset(&c, 0, sizeof c);
    c.name = "hard";
    c.entry = s13_hard;
    c.level = DSCHED_LEVEL_HARD_MIN;
    c.policy = DSCHED_FIFO;
    c.core = 0;
    c.budget_us = 1000;
    c.period_us = 4000;
    g13.h = sim_spawn_cfg(&c);
    memset(&c, 0, sizeof c);
    c.name = "ord";
    c.entry = s13_ord;
    c.level = DSCHED_LEVEL_ORDINARY;
    c.policy = DSCHED_ORDINARY;
    c.core = 0;
    (void)sim_spawn_cfg(&c);
    spawn("poke", s13_poke, NULL, 20, C1);
    if (g13.h == NULL) {
        sim_report("scenario: no hard task");
    }
}

static const char *s13_final(void)
{
    if (g13.rounds != 6) {
        return "the hard task did not finish its rounds";
    }
    return dsched_task_overruns(g13.h) >= 1u ? NULL : "the hard task never spent its budget";
}

/* ----------------------------------------------------------------------------------------- 14 */

static struct { dsched_queue_t *q; dsched_task_t *cons; int sent, recv; uint32_t buf[4]; } g14;

static void s14_cons(void *x)
{
    (void)x;
    for (;;) {
        uint32_t v;
        if (dsched_queue_receive(g14.q, &v, DSCHED_FOREVER) == 0) {
            g14.recv++;
        }
    }
}
static void s14_prod(void *x)
{
    (void)x;
    for (uint32_t i = 0; i < 4; i++) {
        if (dsched_queue_send(g14.q, &i, false, DSCHED_FOREVER, NULL) == 0) {
            g14.sent++;
        }
        sim_work(20);
    }
}
static void s14_killer(void *x)
{
    (void)x;
    dsched_sleep_us(30);
    if (dsched_task_delete(g14.cons) == 0) {
        sim_poison(g14.cons);
    }
}

static void s14_setup(void)
{
    memset(&g14, 0, sizeof g14);
    g14.q = ex_obj(sizeof *g14.q);
    (void)dsched_queue_init(g14.q, g14.buf, sizeof g14.buf[0], 4);
    g14.cons = spawn("cons", s14_cons, NULL, 10, C1);
    spawn("prod", s14_prod, NULL, 12, 0);
    spawn("killer", s14_killer, NULL, 20, 0);
}

static const char *s14_final(void)
{
    int d = g14.sent - (g14.recv + (int)g14.q->count);
    if (g14.sent != 4) {
        return "the producer did not send its four items";
    }
    return d == 0 || d == 1 ? NULL : "items were lost or invented around the delete of the consumer";
}

/* ----------------------------------------------------------------------------------------- 15 */

static struct { dsched_evgrp_t *g; int r[3]; bool d[3]; } g15;

static void s15_w(void *x)
{
    int i = (int)(intptr_t)x;
    uint32_t bits = 1u;
    uint64_t to = DSCHED_FOREVER;
    if (i == 1) {
        bits = 3u;
    } else if (i == 2) {
        to = 1000;
    }
    g15.r[i] = dsched_evgrp_wait(g15.g, bits, false, i == 1, to, NULL);
    g15.d[i] = true;
}
static void s15_set(void *x)
{
    (void)x;
    dsched_sleep_us(1000);
    (void)dsched_evgrp_set(g15.g, 1u, NULL);
    (void)dsched_evgrp_set(g15.g, 2u, NULL);
}

static void s15_setup(void)
{
    memset(&g15, 0, sizeof g15);
    g15.g = ex_obj(sizeof *g15.g);
    dsched_evgrp_init(g15.g);
    spawn("w0", s15_w, (void *)(intptr_t)0, 10, 0);
    spawn("w1", s15_w, (void *)(intptr_t)1, 11, C1);
    spawn("w2", s15_w, (void *)(intptr_t)2, 12, C1);
    spawn("set", s15_set, NULL, 15, 0);
}

static const char *s15_final(void)
{
    for (int i = 0; i < 3; i++) {
        if (!g15.d[i]) {
            return "an event-group waiter never came back";
        }
        if (g15.r[i] != 0 && !(i == 2 && g15.r[i] == E_TIMEOUT)) {
            return "an event-group waiter returned a code it cannot";
        }
    }
    return dsched_waitq_empty(&g15.g->wq) ? NULL : "a waiter is still in the event group";
}

/* ----------------------------------------------------------------------------------------- 16 */

static struct { int a_ticks, a_at_wake, a_at_20, b_ticks; bool woke; } g16;

static void s16_a(void *x) { (void)x; for (int i = 0; i < 100; i++) { sim_work(1000); g16.a_ticks++; } }
static void s16_b(void *x)
{
    (void)x;
    dsched_sleep_us(20000);
    g16.woke = true;
    g16.a_at_wake = g16.a_ticks;
    for (int i = 0; i < 20; i++) { sim_work(1000); g16.b_ticks++; }
    g16.a_at_20 = g16.a_ticks;
}

static void s16_setup(void)
{
    memset(&g16, 0, sizeof g16);
    dsched_task_cfg_t c;
    memset(&c, 0, sizeof c);
    c.name = "a";
    c.entry = s16_a;
    c.level = DSCHED_LEVEL_ORDINARY;
    c.policy = DSCHED_ORDINARY;
    c.core = 0;
    (void)sim_spawn_cfg(&c);
    c.name = "b";
    c.entry = s16_b;
    (void)sim_spawn_cfg(&c);
}

static const char *s16_final(void)
{
    if (!g16.woke) {
        return "the sleeper never woke";
    }
    static char msg[160];
    snprintf(msg, sizeof msg, "a task that slept ten slices starved the other (a ticks while b ran 20: %d)", g16.a_at_20 - g16.a_at_wake);
    return g16.a_at_20 - g16.a_at_wake >= 8 ? NULL : msg;
}

/* ----------------------------------------------------------------------------------------- 17 */

static struct { dsched_mutex_t *m; int done; } g17;

static void s17_low(void *x) { (void)x; (void)dsched_mutex_lock(g17.m, DSCHED_FOREVER); sim_work(800); (void)dsched_mutex_unlock(g17.m); g17.done++; }
static void s17_mid(void *x) { (void)x; dsched_sleep_us(100); sim_work(2000); g17.done++; }
static void s17_high(void *x)
{
    (void)x;
    dsched_sleep_us(300);
    (void)dsched_mutex_lock(g17.m, DSCHED_FOREVER);
    (void)dsched_mutex_unlock(g17.m);
    g17.done++;
}

static void s17_setup(void)
{
    memset(&g17, 0, sizeof g17);
    g17.m = ex_obj(sizeof *g17.m);
    dsched_mutex_init(g17.m, false);
    spawn("low", s17_low, NULL, 5, 0);
    spawn("mid", s17_mid, NULL, 10, 0);
    spawn("high", s17_high, NULL, 20, C1);
}

static const char *s17_final(void)
{
    return g17.done == 3 ? NULL : "the owner that was preempted and then boosted did not finish";
}

/* ----------------------------------------------------------------------------------------- 18 */

static struct { dsched_mutex_t *m1, *m2; int done; } g18;

static void s18_low(void *x)
{
    (void)x;
    (void)dsched_mutex_lock(g18.m1, DSCHED_FOREVER);
    (void)dsched_mutex_lock(g18.m2, DSCHED_FOREVER);
    sim_work(100);
    dsched_sleep_us(500);
    (void)dsched_mutex_unlock(g18.m1);
    sim_work(200);
    (void)dsched_mutex_unlock(g18.m2);
    g18.done++;
}
static void s18_h1(void *x) { (void)x; dsched_sleep_us(50); (void)dsched_mutex_lock(g18.m1, DSCHED_FOREVER); (void)dsched_mutex_unlock(g18.m1); g18.done++; }
static void s18_h2(void *x) { (void)x; dsched_sleep_us(60); (void)dsched_mutex_lock(g18.m2, DSCHED_FOREVER); (void)dsched_mutex_unlock(g18.m2); g18.done++; }

static void s18_setup(void)
{
    memset(&g18, 0, sizeof g18);
    g18.m1 = ex_obj(sizeof *g18.m1);
    g18.m2 = ex_obj(sizeof *g18.m2);
    dsched_mutex_init(g18.m1, false);
    dsched_mutex_init(g18.m2, false);
    spawn("low", s18_low, NULL, 5, 0);
    spawn("h1", s18_h1, NULL, 20, C1);
    spawn("h2", s18_h2, NULL, 15, 0);
}

static const char *s18_final(void)
{
    return g18.done == 3 ? NULL : "two mutexes held, one released: someone did not finish";
}

/* ------------------------------------------------------------------------------------------ */

#define SC(i, nm, cores, lim, ex, hk, acc) \
    { nm, cores, lim, acc, ex, hk, s##i##_setup, s##i##_final }

const ex_scenario_t ex_scenarios[] = {
    SC(1,  "01 give against block",                    1, 3000, true,  NULL, true),
    SC(2,  "02 give against timeout",                  1, 4000, true,  NULL, true),
    SC(3,  "03 interrupt give against block",          1, 3000, true,  NULL, true),
    SC(4,  "04 two givers and two takers",             1, 3000, true,  NULL, true),
    SC(5,  "05 suspend, wake and resume",              1, 3000, true,  NULL, true),
    SC(6,  "06 delete of running, blocked, timing out", 1, 3000, true,  NULL, false),
    SC(7,  "07 self-delete and storage reuse",         1, 6000, false, &s7_hooks, false),
    SC(8,  "08 contended mutex, waiter times out",     1, 6000, false, NULL, true),
    SC(9,  "09 two-mutex chain across cores",          1, 4000, false, NULL, true),
    SC(10, "10 steal against home choice",             2, 3000, true,  NULL, true),
    SC(11, "11 idle entry against directed interrupt", 1, 3000, true,  NULL, true),
    SC(12, "12 timer stop, expiry and restart",        1, 5000, true,  NULL, false),
    SC(13, "13 budget end against block and unlock",   1, 30000, false, NULL, true),
    SC(14, "14 queue with deletes",                    1, 3000, false, NULL, false),
    SC(15, "15 event group, one waiter times out",     1, 4000, false, NULL, true),
    SC(16, "16 ordinary credit after a long sleep",     1, 110000, false, NULL, true),
    SC(17, "17 owner preempted, then boosted",          1, 6000, false, NULL, true),
    SC(18, "18 two mutexes held, one released",         1, 6000, false, NULL, true),
};
const unsigned ex_scenario_count = sizeof ex_scenarios / sizeof ex_scenarios[0];
