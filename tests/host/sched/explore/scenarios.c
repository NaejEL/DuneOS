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
    void *stack = ex_stack();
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
        (void)dsched_task_init(t, &g7.cfg);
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
    if (dsched_service_start(g7.svc, ex_stack(), SIM_STACK_BYTES, "svc") != 0 || dsched_task_init(g7.t, &g7.cfg) != 0) {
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
    g12.stopped = dsched_timer_stop(g12.tm) == 0;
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
    ex_guard_exempt_range(&g12.tm->cb, sizeof g12.tm->cb);
    if (dsched_service_start(g12.svc, ex_stack(), SIM_STACK_BYTES, "svc") != 0) {
        sim_report("scenario: no service");
    }
    spawn("ctl", s12_ctl, NULL, 10, C1);
}

static const char *s12_final(void)
{
    return g12.late == 0 ? NULL : "a stopped timer fired afterwards, or the restarted one did not fire once";
}

/* ----------------------------------------------------------------------------------------- 13 */

static struct { dsched_mutex_t *m; dsched_sem_t *s; dsched_task_t *h; int rounds; int ord; } g13;

static void s13_hard(void *x)
{
    (void)x;
    for (int i = 0; i < 3; i++) {
        (void)dsched_mutex_lock(g13.m, DSCHED_FOREVER);
        sim_work(400);
        (void)dsched_mutex_unlock(g13.m);
        (void)dsched_sem_take(g13.s, 300);
        g13.rounds++;
    }
}
static void s13_ord(void *x) { (void)x; for (int i = 0; i < 30; i++) { sim_work(100); g13.ord++; } }
static void s13_poke(void *x)
{
    (void)x;
    for (int i = 0; i < 3; i++) {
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
    if (g13.rounds != 3) {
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

/* ----------------------------------------------------------------------------------------- 19 */

static struct { int ran; } g19;

static void s19_any(void *x) { (void)x; g19.ran++; sim_work(100); }
static void s19_busy(void *x) { (void)x; sim_work(300); }

static void s19_setup(void)
{
    memset(&g19, 0, sizeof g19);
    spawn("busy0", s19_busy, NULL, 20, 0);
    spawn("busy1", s19_busy, NULL, 15, 1);
    dsched_task_cfg_t c;
    memset(&c, 0, sizeof c);
    c.name = "any01";
    c.entry = s19_any;
    c.level = 10;
    c.policy = DSCHED_FIFO;
    c.core = 0;
    c.allowed = 3u;
    if (sim_spawn_cfg(&c) == NULL) {
        sim_report("scenario: no task with a restricted allowed set");
    }
}

/* The explorer's own check ("a task runs on a core outside its allowed set") is what fails when core 2 takes it. */
static const char *s19_final(void) { return g19.ran == 1 ? NULL : "the task allowed on cores 0 and 1 did not run exactly once"; }

/* ----------------------------------------------------------------------------------------- 20 */

static struct { dsched_evgrp_t *g; dsched_task_t *w[3]; int r[3]; bool d[3]; bool gone; } g20;

static void s20_w(void *x)
{
    int i = (int)(intptr_t)x;
    g20.r[i] = dsched_evgrp_wait(g20.g, 1u, false, false, DSCHED_FOREVER, NULL);
    g20.d[i] = true;
}
static void s20_set(void *x) { (void)x; sim_work(3); (void)dsched_evgrp_set(g20.g, 1u, NULL); }
static void s20_kill(void *x)
{
    (void)x;
    sim_work(3);
    if (dsched_task_delete(g20.w[1]) == 0) {
        sim_poison(g20.w[1]);
        g20.gone = true;
    }
}

static void s20_setup(void)
{
    memset(&g20, 0, sizeof g20);
    g20.g = ex_obj(sizeof *g20.g);
    dsched_evgrp_init(g20.g);
    g20.w[0] = spawn("w0", s20_w, (void *)(intptr_t)0, 10, C1);
    g20.w[1] = spawn("w1", s20_w, (void *)(intptr_t)1, 9, C1);
    g20.w[2] = spawn("w2", s20_w, (void *)(intptr_t)2, 8, C1);
    spawn("set", s20_set, NULL, 15, 0);
    spawn("kill", s20_kill, NULL, 30, C1);
}

static const char *s20_final(void)
{
    if (!g20.d[0] || !g20.d[2] || g20.r[0] != 0 || g20.r[2] != 0) {
        return "a waiter the set satisfied did not come back with success";
    }
    if (!g20.gone && !g20.d[1]) {
        return "the waiter that was not deleted never came back";
    }
    return dsched_waitq_empty(&g20.g->wq) || g20.gone ? NULL : "a waiter is still in the event group";
}

/* ----------------------------------------------------------------------------------------- 21 */

static struct { dsched_task_t *v; dsched_task_t *svc; int dead; int ret; bool deleted; } g21;

/* The core calls this when delete has found its victim neither free nor a zombie. A victim already reaped reads as poison:
 * that schedule deleted a dead handle, which nothing promises anything about. */
static void h_delete_probe(const dsched_task_t *t);

void dsched_check_delete_begun(const dsched_task_t *t)
{
    if (t->state > DSCHED_ST_ZOMBIE) {
        ex_discard_run();
    }
    h_delete_probe(t);
}

static void s21_body(void *x) { (void)x; sim_work(15); }
static void s21_kill(void *x)
{
    (void)x;
    sim_work(10);
    g21.ret = dsched_task_delete(g21.v);
    if (g21.ret == 0) {
        sim_poison(g21.v);
        g21.deleted = true;
    }
}
static void s21_dead(dsched_task_t *t) { if (t == g21.v) { g21.dead++; } }
static const dsched_hooks_t s21_hooks = { .task_dead = s21_dead };

static void s21_setup(void)
{
    memset(&g21, 0, sizeof g21);
    g21.svc = ex_obj(sizeof(dsched_task_t));
    if (dsched_service_start(g21.svc, ex_stack(), SIM_STACK_BYTES, "svc") != 0) {
        sim_report("scenario: no service");
    }
    g21.v = spawn("victim", s21_body, NULL, 10, C1);
    spawn("kill", s21_kill, NULL, 12, 0);
}

static const char *s21_final(void)
{
    if (g21.deleted && g21.dead != 0) {
        return "a deleted task was also handed back as ended";
    }
    return g21.dead <= 1 ? NULL : "the storage of a task that ended was handed back twice";
}

/* ----------------------------------------------------------------------------------------- 22 */

static struct { dsched_timer_t *tm; dsched_task_t *svc; int late; bool stopped; } g22;

static void s22_cb(void *x) { (void)x; if (g22.stopped) { g22.late++; } }
static void s22_ctl(void *x)
{
    (void)x;
    (void)dsched_timer_start(g22.tm, 100, 0);
    sim_work(100);
    g22.stopped = dsched_timer_stop(g22.tm) == 0;      /* -EBUSY: the callback runs or is about to, and is not recalled */
}

static void s22_setup(void)
{
    memset(&g22, 0, sizeof g22);
    g22.tm = ex_obj(sizeof *g22.tm);
    g22.svc = ex_obj(sizeof(dsched_task_t));
    dsched_timer_init(g22.tm, s22_cb, NULL);
    ex_guard_exempt_range(&g22.tm->cb, sizeof g22.tm->cb);
    if (dsched_service_start(g22.svc, ex_stack(), SIM_STACK_BYTES, "svc") != 0) {
        sim_report("scenario: no service");
    }
    /* the controller on the core the service does not call home, so that the stop and the claim are two cores' */
    spawn("ctl", s22_ctl, NULL, 10, g22.svc->home == 0u ? C1 : 0);
}

static const char *s22_final(void) { return g22.late == 0 ? NULL : "a timer callback started after dsched_timer_stop() returned"; }

/* ----------------------------------------------------------------------------------------- 23 */

static struct { dsched_evgrp_t *g; bool done; } g23;

static void s23_w(void *x)
{
    (void)x;
    (void)dsched_evgrp_wait(g23.g, 1u, true, false, DSCHED_FOREVER, NULL);
    dsched_evgrp_deinit(g23.g);
    ex_unguarded_begin();
    memset(g23.g, 0xDD, sizeof *g23.g);
    ex_unguarded_end();
    g23.done = true;
}
static void s23_set(void *x) { (void)x; sim_work(5); (void)dsched_evgrp_set(g23.g, 1u, NULL); }

static void s23_setup(void)
{
    memset(&g23, 0, sizeof g23);
    g23.g = ex_obj(sizeof *g23.g);
    dsched_evgrp_init(g23.g);
    spawn("w", s23_w, NULL, 10, C1);
    spawn("set", s23_set, NULL, 10, 0);
}

static const char *s23_final(void)
{
    if (!g23.done) {
        return "the waiter never came back";
    }
    const uint8_t *m = (const uint8_t *)(const void *)g23.g;
    for (size_t i = 0; i < sizeof *g23.g; i++) {
        if (m[i] != 0xDDu) {
            return "the setter wrote into an event group its waiter had destroyed";
        }
    }
    return NULL;
}

/* ----------------------------------------------------------------------------------------- 24 */

static struct { dsched_evgrp_t *g; int n; uint32_t left; } g24;

static void s24_w(void *x) { (void)x; if (dsched_evgrp_wait(g24.g, 1u, true, false, DSCHED_FOREVER, NULL) == 0) { g24.n++; } }
static void s24_set(void *x) { (void)x; sim_work(5); (void)dsched_evgrp_set(g24.g, 1u, NULL); }

static void s24_setup(void)
{
    memset(&g24, 0, sizeof g24);
    g24.g = ex_obj(sizeof *g24.g);
    dsched_evgrp_init(g24.g);
    spawn("w0", s24_w, NULL, 10, C1);
    spawn("w1", s24_w, NULL, 9, C1);
    spawn("set", s24_set, NULL, 12, 0);
}

static const char *s24_final(void)
{
    if (g24.n != 2) {
        return "one set did not wake both waiters of a bit they clear";
    }
    return g24.g->bits == 0u ? NULL : "the bit the waiters clear is still set";
}

/* ----------------------------------------------------------------------------------------- 25 */

static struct { dsched_sem_t *s; dsched_task_t *w; int got; bool gone; } g25;

static void s25_w(void *x) { (void)x; if (dsched_sem_take(g25.s, DSCHED_FOREVER) == 0) { g25.got++; } for (;;) { sim_work(400); } }
static void s25_giver(void *x) { (void)x; sim_work(5); (void)dsched_sem_give(g25.s, NULL); }
static void s25_kill(void *x)
{
    (void)x;
    sim_work(5);
    if (dsched_task_delete(g25.w) == 0) {
        sim_poison(g25.w);
        g25.gone = true;
    }
}

static void s25_setup(void)
{
    memset(&g25, 0, sizeof g25);
    g25.s = ex_obj(sizeof *g25.s);
    dsched_sem_init(g25.s, 4, 0);
    g25.w = spawn("w", s25_w, NULL, 10, C1);
    spawn("give", s25_giver, NULL, 12, 0);
    spawn("kill", s25_kill, NULL, 30, C1);
}

static const char *s25_final(void)
{
    if (!g25.gone) {
        return "the waiter was not deleted";
    }
    return g25.got + (int)g25.s->count == 1 ? NULL : "the token of one give was lost or made twice around the delete of its waiter";
}

/* ----------------------------------------------------------------------------------------- 26 */

static uint8_t *g26_mem;
static struct { dsched_task_t *svc; bool fired; } g26;

static void s26_cb(void *x) { (void)x; g26.fired = true; ex_unguarded_begin(); memset(g26_mem, 0xDD, sizeof(dsched_timer_t)); ex_unguarded_end(); }
static void s26_ctl(void *x) { (void)x; (void)dsched_timer_start((dsched_timer_t *)(void *)g26_mem, 20, 0); sim_work(200); }

static void s26_setup(void)
{
    memset(&g26, 0, sizeof g26);
    g26_mem = ex_obj(sizeof(dsched_timer_t));
    dsched_timer_t *tm = (dsched_timer_t *)(void *)g26_mem;
    dsched_timer_init(tm, s26_cb, NULL);
    ex_guard_exempt_range(&tm->cb, sizeof tm->cb);
    g26.svc = ex_obj(sizeof(dsched_task_t));
    if (dsched_service_start(g26.svc, ex_stack(), SIM_STACK_BYTES, "svc") != 0) {
        sim_report("scenario: no service");
    }
    spawn("ctl", s26_ctl, NULL, 10, C1);
}

static const char *s26_final(void)
{
    for (size_t i = 0; i < sizeof(dsched_timer_t); i++) {
        if (g26_mem[i] != 0xDDu) {
            return "the service wrote into a timer its callback had freed";
        }
    }
    return g26.fired ? NULL : "the timer did not fire";
}

/* ----------------------------------------------------------------------------------------- 27 */

static struct { dsched_task_t *v; int calls; int bad; bool dead; } g27;

static bool s27_ovf(dsched_task_t *t)
{
    g27.calls++;
    ex_unguarded_begin();
    bool freed = t->state == DSCHED_ST_FREE;
    ex_unguarded_end();
    if (t == g27.v && (g27.dead || freed)) {
        g27.bad++;
    }
    return true;
}
static void s27_dead(dsched_task_t *t) { if (t == g27.v) { g27.dead = true; } }
static const dsched_hooks_t s27_hooks = { .task_dead = s27_dead, .stack_overflow = s27_ovf };

static void s27_body(void *x) { (void)x; sim_work(5); memset(dsched_current()->stack_base, 0, 4); }
static void s27_low(void *x) { (void)x; for (;;) { sim_work(100); } }

static void s27_setup(void)
{
    memset(&g27, 0, sizeof g27);
    dsched_task_t *svc = ex_obj(sizeof(dsched_task_t));
    if (dsched_service_start(svc, ex_stack(), SIM_STACK_BYTES, "svc") != 0) {
        sim_report("scenario: no service");
    }
    g27.v = spawn("ovf", s27_body, NULL, 10, 0);
    spawn("low", s27_low, NULL, 5, C1);
}

static const char *s27_final(void)
{
    return g27.bad == 0 && g27.calls >= 1 ? NULL : "the stack-overflow hook was not called, or got a task that was already handed back";
}

/* ----------------------------------------------------------------------------------------- 28 */

static struct { uint64_t done; } g28;

static void s28_any(void *x) { (void)x; sim_work(100); g28.done = sim_now(); }
static void s28_hog(void *x) { (void)x; dsched_sleep_us(50); sim_work(1000); }

static void s28_setup(void)
{
    memset(&g28, 0, sizeof g28);
    spawn("hog", s28_hog, NULL, 20, 0);
    dsched_task_cfg_t c;
    memset(&c, 0, sizeof c);
    c.name = "any";
    c.entry = s28_any;
    c.level = 10;
    c.policy = DSCHED_FIFO;
    c.core = 0;
    c.allowed = (uint8_t)((1u << NC) - 1u);
    if (sim_spawn_cfg(&c) == NULL) {
        sim_report("scenario: no any task");
    }
}

static const char *s28_final(void)
{
    return g28.done != 0u && g28.done <= 400u ? NULL : "an any task preempted at home did not finish on the idle core within its own work";
}

/* ----------------------------------------------------------------------------------------- 29 */

static struct { dsched_sem_t *s; int ran; uint64_t at[2]; } g29;

static void s29_t(void *x) { int i = (int)(intptr_t)x; (void)dsched_sem_take(g29.s, DSCHED_FOREVER); sim_work(100); g29.at[i] = sim_now(); g29.ran++; }
static void s29_give(void *x) { (void)x; sim_work(20); (void)dsched_sem_give(g29.s, NULL); (void)dsched_sem_give(g29.s, NULL); sim_work(2000); }

static void s29_setup(void)
{
    memset(&g29, 0, sizeof g29);
    g29.s = ex_obj(sizeof *g29.s);
    dsched_sem_init(g29.s, 4, 0);
    dsched_task_cfg_t c;
    memset(&c, 0, sizeof c);
    c.policy = DSCHED_FIFO;
    c.level = 10;
    c.core = 0;
    c.allowed = (uint8_t)((1u << NC) - 1u);
    c.name = "a0";
    c.entry = s29_t;
    c.arg = (void *)(intptr_t)0;
    (void)sim_spawn_cfg(&c);
    c.name = "a1";
    c.arg = (void *)(intptr_t)1;
    (void)sim_spawn_cfg(&c);
    spawn("give", s29_give, NULL, 20, 0);
}

static const char *s29_final(void)
{
    return g29.ran == 2 && g29.at[0] <= 400u && g29.at[1] <= 400u ? NULL : "two any tasks woken in a row did not both start on the idle cores";
}

/* ------------------------------------------------------------------------------------------ */

/* ------------------------------------------------------------------------------- 30 to 47: a stop against a handed result */

/* An object (mutex, semaphore, queue) hands its result to the waiter V; a controller on V's core stops V (delete, or suspend and resume)
 * while V has the result and has not taken it, with no other waiter, a lower one or a higher one. Whatever the order, one unit of the
 * object is made, and exactly one of the tasks that ask for it gets it; a mutex ends free with nobody waiting. */
enum { OBJ_MUTEX, OBJ_SEM, OBJ_QUEUE, OBJ_EVGRP };
enum { ACT_DELETE, ACT_SUSPEND };
enum { X_NONE, X_LOW, X_HIGH };

static struct {
    int obj, act, x;
    dsched_mutex_t *m;
    dsched_sem_t *s;
    dsched_queue_t *q;
    dsched_evgrp_t *eg;
    uint32_t *qstore;
    dsched_task_t *v;
    dsched_task_t *svc;
    int got[2];          /* V, X */
    bool gone;
    bool ran_suspended;  /* the victim took its result while it was suspended */
    bool owned;          /* the victim had taken the mutex (not just been handed it) when it was deleted: the mutex stays held (C2) */
    int made;
} gh;

static bool h_take(int who, uint64_t timeout)
{
    int r = -1;
    switch (gh.obj) {
    case OBJ_MUTEX:
        r = dsched_mutex_lock(gh.m, timeout);
        if (r == 0) {
            sim_work(1);
            (void)dsched_mutex_unlock(gh.m);
        }
        break;
    case OBJ_SEM:
        r = dsched_sem_take(gh.s, timeout);
        break;
    case OBJ_EVGRP:
        r = dsched_evgrp_wait(gh.eg, 1u, true, false, timeout, NULL);
        break;
    default: {
        uint32_t item = 0;
        r = dsched_queue_receive(gh.q, &item, timeout);
        break;
    }
    }
    if (r == 0) {
        gh.got[who]++;
    }
    return r == 0;
}

static void h_v(void *x) { (void)x; (void)h_take(0, DSCHED_FOREVER); for (;;) { (void)dsched_task_suspend(NULL); } }
static void h_x(void *x) { (void)x; (void)h_take(1, DSCHED_FOREVER); for (;;) { (void)dsched_task_suspend(NULL); } }

static void h_giver(void *x)
{
    (void)x;
    switch (gh.obj) {
    case OBJ_MUTEX:
        (void)dsched_mutex_lock(gh.m, DSCHED_FOREVER);
        sim_work(1);
        (void)dsched_mutex_unlock(gh.m);
        break;
    case OBJ_SEM:
        sim_work(1);
        (void)dsched_sem_give(gh.s, NULL);
        break;
    case OBJ_EVGRP:
        sim_work(1);
        (void)dsched_evgrp_set(gh.eg, 1u, NULL);
        break;
    default: {
        uint32_t item = 7;
        sim_work(1);
        (void)dsched_queue_send(gh.q, &item, false, 0, NULL);
        break;
    }
    }
    gh.made++;
}

/* Seen by the delete itself, in its locked section: whether the victim has taken the mutex or was only handed it. */
static void h_delete_probe(const dsched_task_t *t)
{
    if (gh.act == ACT_DELETE && t == gh.v && gh.obj == OBJ_MUTEX && gh.m != NULL) {
        gh.owned = gh.m->owner == t && (t->wait_kind & DSCHED_WK_HANDED) == 0u;
    }
}

static void h_ctl(void *x)
{
    (void)x;
    sim_work(2);
    if (gh.act == ACT_DELETE) {
        if (dsched_task_delete(gh.v) == 0) {
            sim_poison(gh.v);
            gh.gone = true;
        }
    } else {
        /* An event group is stopped twice: the second stop finds the waiter, resumed by the first, back inside its wait. */
        for (int round = 0; round < (gh.obj == OBJ_EVGRP ? 2 : 1); round++) {
            if (dsched_task_suspend(gh.v) == 0) {
                int before = gh.got[0];
                sim_work(1);
                /* A suspended task is off its core and in no wait list: nothing it waits for can reach it until the resume. */
                ex_unguarded_begin();
                bool still = gh.v->state == DSCHED_ST_SUSPENDED;
                ex_unguarded_end();
                gh.ran_suspended |= gh.got[0] != before || !still;
            }
            dsched_task_resume(gh.v);
        }
    }
}

static void h_setup(int obj, int act, int xmode, int ctl_core)
{
    memset(&gh, 0, sizeof gh);
    gh.obj = obj;
    gh.act = act;
    gh.x = xmode;
    if (obj == OBJ_MUTEX) {
        gh.m = ex_obj(sizeof *gh.m);
        dsched_mutex_init(gh.m, false);
    } else if (obj == OBJ_SEM) {
        gh.s = ex_obj(sizeof *gh.s);
        dsched_sem_init(gh.s, 4, 0);
    } else if (obj == OBJ_EVGRP) {
        gh.eg = ex_obj(sizeof *gh.eg);
        dsched_evgrp_init(gh.eg);
    } else {
        gh.q = ex_obj(sizeof *gh.q);
        gh.qstore = ex_obj(4u * sizeof(uint32_t));
        dsched_queue_init(gh.q, gh.qstore, sizeof(uint32_t), 4);
    }
    gh.svc = ex_obj(sizeof(dsched_task_t));
    if (dsched_service_start(gh.svc, ex_stack(), SIM_STACK_BYTES, "svc") != 0) {
        sim_report("scenario: no service");
    }
    gh.v = spawn("v", h_v, NULL, 10, C1);
    if (xmode != X_NONE) {
        spawn("x", h_x, NULL, xmode == X_HIGH ? 20 : 8, C1);
    }
    spawn("giver", h_giver, NULL, 12, 0);
    spawn("ctl", h_ctl, NULL, 14, ctl_core);
}

static const char *h_final(void)
{
    int taken = gh.got[0] + gh.got[1];
    if (gh.obj == OBJ_MUTEX && gh.owned) {
        return NULL;
    }
    if (gh.obj == OBJ_MUTEX) {
        if (gh.m->depth != 0u || gh.m->owner != NULL || !dsched_waitq_empty(&gh.m->wq)) {
            static char free_why[128];
            snprintf(free_why, sizeof free_why, "the mutex is not free with nobody waiting at the end (depth %u, owner %s, waiters %s, v %d x %d, deleted %d)",
                     (unsigned)gh.m->depth, gh.m->owner != NULL ? "set" : "none", dsched_waitq_empty(&gh.m->wq) ? "none" : "some", gh.got[0], gh.got[1], gh.gone ? 1 : 0);
            return free_why;
        }
        bool v_ok = gh.gone || gh.got[0] == 1;
        bool x_ok = gh.x == X_NONE || gh.got[1] == 1;
        static char why[96];
        snprintf(why, sizeof why, "a task that asked for the mutex never got it, or got it twice (v %d, x %d, deleted %d)", gh.got[0], gh.got[1], gh.gone ? 1 : 0);
        return v_ok && x_ok && gh.got[0] <= 1 && gh.got[1] <= 1 ? NULL : why;
    }
    if (gh.ran_suspended) {
        return "a suspended task took the result it was waiting for, or is no longer suspended";
    }
    unsigned left = gh.obj == OBJ_SEM ? gh.s->count : gh.obj == OBJ_EVGRP ? (unsigned)(dsched_evgrp_get(gh.eg) & 1u) : (unsigned)gh.q->count;
    if (gh.obj == OBJ_EVGRP && gh.x != X_NONE) {
        /* One set satisfies every waiter on the value it made, so two waiters can both take the one bit. */
        return left == 0u && taken >= 1 && taken <= 2 ? NULL : "the bit that was set was lost, or left in the group after a waiter took it";
    }
    return (unsigned)taken + left == 1u ? NULL : "the one unit that was made was lost or counted twice around the stop";
}

#define HS(n, o, a, x) \
    static void s##n##_setup(void) { h_setup(o, a, x, C1); } \
    static const char *s##n##_final(void) { return h_final(); }
HS(30, OBJ_MUTEX, ACT_DELETE,  X_NONE)
HS(31, OBJ_MUTEX, ACT_DELETE,  X_LOW)
HS(32, OBJ_MUTEX, ACT_DELETE,  X_HIGH)
HS(33, OBJ_MUTEX, ACT_SUSPEND, X_NONE)
HS(34, OBJ_MUTEX, ACT_SUSPEND, X_LOW)
HS(35, OBJ_MUTEX, ACT_SUSPEND, X_HIGH)
HS(36, OBJ_SEM,   ACT_DELETE,  X_NONE)
HS(37, OBJ_SEM,   ACT_DELETE,  X_LOW)
HS(38, OBJ_SEM,   ACT_SUSPEND, X_NONE)
HS(39, OBJ_SEM,   ACT_SUSPEND, X_LOW)
HS(40, OBJ_QUEUE, ACT_DELETE,  X_NONE)
HS(41, OBJ_QUEUE, ACT_DELETE,  X_LOW)
HS(42, OBJ_QUEUE, ACT_SUSPEND, X_NONE)
HS(43, OBJ_QUEUE, ACT_SUSPEND, X_LOW)
HS(44, OBJ_MUTEX, ACT_DELETE,  X_HIGH)
HS(45, OBJ_MUTEX, ACT_SUSPEND, X_HIGH)

/* ------------------------------------------------------------------------ 46, 47: the delete race, aligned and with no cost */

static struct { dsched_task_t *v; dsched_task_t *svc; int dead; bool deleted; unsigned w; } g46;

static void s46_body(void *x) { (void)x; sim_work(g46.w); }
static void s46_kill(void *x)
{
    (void)x;
    sim_work(g46.w);
    if (dsched_task_delete(g46.v) == 0) {
        sim_poison(g46.v);
        g46.deleted = true;
    }
}
static void s46_dead(dsched_task_t *t) { if (t == g46.v) { g46.dead++; } }
static const dsched_hooks_t s46_hooks = { .task_dead = s46_dead };

static void s46_make(unsigned w)
{
    memset(&g46, 0, sizeof g46);
    g46.w = w;
    g46.svc = ex_obj(sizeof(dsched_task_t));
    if (dsched_service_start(g46.svc, ex_stack(), SIM_STACK_BYTES, "svc") != 0) {
        sim_report("scenario: no service");
    }
    g46.v = spawn("victim", s46_body, NULL, 10, C1);
    spawn("kill", s46_kill, NULL, 12, 0);
}
static void s46_setup(void) { s46_make(10); }
static void s47_setup(void) { s46_make(10); }
static const char *s46_final(void)
{
    if (g46.deleted && g46.dead != 0) {
        return "a deleted task was also handed back as ended";
    }
    return g46.dead <= 1 ? NULL : "the storage of a task that ended was handed back twice";
}
static const char *s47_final(void) { return s46_final(); }
static void s48_setup(void) { s46_make(30); }
static const char *s48_final(void) { return s46_final(); }
/* 92 to 97: the event group in the same family, suspend only: a delete after the bits were handed to the waiter is not given back. */
static void s92_setup(void) { h_setup(OBJ_EVGRP, ACT_SUSPEND, X_NONE, 0); }
static const char *s92_final(void) { return h_final(); }
static void s93_setup(void) { h_setup(OBJ_EVGRP, ACT_SUSPEND, X_LOW, 0); }
static const char *s93_final(void) { return h_final(); }
static void s94_setup(void) { h_setup(OBJ_EVGRP, ACT_SUSPEND, X_NONE, C1); }
static const char *s94_final(void) { return h_final(); }

static void s49_setup(void) { h_setup(OBJ_MUTEX, ACT_DELETE, X_HIGH, C1); }
static const char *s49_final(void) { return h_final(); }



/* ------------------------------------------------------------------------ 50 to 91: the same stops in both placements, with and without kernel cost.
 * 30 to 43 put the stopper on the victim's core with no cost. The stopper on the other core is what a stop from another CPU is; the cost makes
 * a lock hold take time, so that a task can find a result it has been given back. `ctl` is on core 0 (the giver's) or on the victim's core. */
static void s50_setup(void) { h_setup(OBJ_MUTEX, ACT_DELETE, X_NONE, 0); }
static const char *s50_final(void) { return h_final(); }
static void s51_setup(void) { h_setup(OBJ_MUTEX, ACT_DELETE, X_LOW, 0); }
static const char *s51_final(void) { return h_final(); }
static void s52_setup(void) { h_setup(OBJ_MUTEX, ACT_DELETE, X_HIGH, 0); }
static const char *s52_final(void) { return h_final(); }
static void s53_setup(void) { h_setup(OBJ_MUTEX, ACT_SUSPEND, X_NONE, 0); }
static const char *s53_final(void) { return h_final(); }
static void s54_setup(void) { h_setup(OBJ_MUTEX, ACT_SUSPEND, X_LOW, 0); }
static const char *s54_final(void) { return h_final(); }
static void s55_setup(void) { h_setup(OBJ_MUTEX, ACT_SUSPEND, X_HIGH, 0); }
static const char *s55_final(void) { return h_final(); }
static void s56_setup(void) { h_setup(OBJ_SEM, ACT_DELETE, X_NONE, 0); }
static const char *s56_final(void) { return h_final(); }
static void s57_setup(void) { h_setup(OBJ_SEM, ACT_DELETE, X_LOW, 0); }
static const char *s57_final(void) { return h_final(); }
static void s58_setup(void) { h_setup(OBJ_SEM, ACT_SUSPEND, X_NONE, 0); }
static const char *s58_final(void) { return h_final(); }
static void s59_setup(void) { h_setup(OBJ_SEM, ACT_SUSPEND, X_LOW, 0); }
static const char *s59_final(void) { return h_final(); }
static void s60_setup(void) { h_setup(OBJ_QUEUE, ACT_DELETE, X_NONE, 0); }
static const char *s60_final(void) { return h_final(); }
static void s61_setup(void) { h_setup(OBJ_QUEUE, ACT_DELETE, X_LOW, 0); }
static const char *s61_final(void) { return h_final(); }
static void s62_setup(void) { h_setup(OBJ_QUEUE, ACT_SUSPEND, X_NONE, 0); }
static const char *s62_final(void) { return h_final(); }
static void s63_setup(void) { h_setup(OBJ_QUEUE, ACT_SUSPEND, X_LOW, 0); }
static const char *s63_final(void) { return h_final(); }
static void s64_setup(void) { h_setup(OBJ_MUTEX, ACT_DELETE, X_NONE, C1); }
static const char *s64_final(void) { return h_final(); }
static void s65_setup(void) { h_setup(OBJ_MUTEX, ACT_DELETE, X_LOW, C1); }
static const char *s65_final(void) { return h_final(); }
static void s66_setup(void) { h_setup(OBJ_MUTEX, ACT_DELETE, X_HIGH, C1); }
static const char *s66_final(void) { return h_final(); }
static void s67_setup(void) { h_setup(OBJ_MUTEX, ACT_SUSPEND, X_NONE, C1); }
static const char *s67_final(void) { return h_final(); }
static void s68_setup(void) { h_setup(OBJ_MUTEX, ACT_SUSPEND, X_LOW, C1); }
static const char *s68_final(void) { return h_final(); }
static void s69_setup(void) { h_setup(OBJ_MUTEX, ACT_SUSPEND, X_HIGH, C1); }
static const char *s69_final(void) { return h_final(); }
static void s70_setup(void) { h_setup(OBJ_SEM, ACT_DELETE, X_NONE, C1); }
static const char *s70_final(void) { return h_final(); }
static void s71_setup(void) { h_setup(OBJ_SEM, ACT_DELETE, X_LOW, C1); }
static const char *s71_final(void) { return h_final(); }
static void s72_setup(void) { h_setup(OBJ_SEM, ACT_SUSPEND, X_NONE, C1); }
static const char *s72_final(void) { return h_final(); }
static void s73_setup(void) { h_setup(OBJ_SEM, ACT_SUSPEND, X_LOW, C1); }
static const char *s73_final(void) { return h_final(); }
static void s74_setup(void) { h_setup(OBJ_QUEUE, ACT_DELETE, X_NONE, C1); }
static const char *s74_final(void) { return h_final(); }
static void s75_setup(void) { h_setup(OBJ_QUEUE, ACT_DELETE, X_LOW, C1); }
static const char *s75_final(void) { return h_final(); }
static void s76_setup(void) { h_setup(OBJ_QUEUE, ACT_SUSPEND, X_NONE, C1); }
static const char *s76_final(void) { return h_final(); }
static void s77_setup(void) { h_setup(OBJ_QUEUE, ACT_SUSPEND, X_LOW, C1); }
static const char *s77_final(void) { return h_final(); }
static void s78_setup(void) { h_setup(OBJ_MUTEX, ACT_DELETE, X_NONE, 0); }
static const char *s78_final(void) { return h_final(); }
static void s79_setup(void) { h_setup(OBJ_MUTEX, ACT_DELETE, X_LOW, 0); }
static const char *s79_final(void) { return h_final(); }
static void s80_setup(void) { h_setup(OBJ_MUTEX, ACT_DELETE, X_HIGH, 0); }
static const char *s80_final(void) { return h_final(); }
static void s81_setup(void) { h_setup(OBJ_MUTEX, ACT_SUSPEND, X_NONE, 0); }
static const char *s81_final(void) { return h_final(); }
static void s82_setup(void) { h_setup(OBJ_MUTEX, ACT_SUSPEND, X_LOW, 0); }
static const char *s82_final(void) { return h_final(); }
static void s83_setup(void) { h_setup(OBJ_MUTEX, ACT_SUSPEND, X_HIGH, 0); }
static const char *s83_final(void) { return h_final(); }
static void s84_setup(void) { h_setup(OBJ_SEM, ACT_DELETE, X_NONE, 0); }
static const char *s84_final(void) { return h_final(); }
static void s85_setup(void) { h_setup(OBJ_SEM, ACT_DELETE, X_LOW, 0); }
static const char *s85_final(void) { return h_final(); }
static void s86_setup(void) { h_setup(OBJ_SEM, ACT_SUSPEND, X_NONE, 0); }
static const char *s86_final(void) { return h_final(); }
static void s87_setup(void) { h_setup(OBJ_SEM, ACT_SUSPEND, X_LOW, 0); }
static const char *s87_final(void) { return h_final(); }
static void s88_setup(void) { h_setup(OBJ_QUEUE, ACT_DELETE, X_NONE, 0); }
static const char *s88_final(void) { return h_final(); }
static void s89_setup(void) { h_setup(OBJ_QUEUE, ACT_DELETE, X_LOW, 0); }
static const char *s89_final(void) { return h_final(); }
static void s90_setup(void) { h_setup(OBJ_QUEUE, ACT_SUSPEND, X_NONE, 0); }
static const char *s90_final(void) { return h_final(); }
static void s91_setup(void) { h_setup(OBJ_QUEUE, ACT_SUSPEND, X_LOW, 0); }
static const char *s91_final(void) { return h_final(); }


/* ------------------------------------------------------------------ 95: a stack fault against a delete */

static struct { dsched_task_t *v; int calls; int bad; bool dead; } g95;

static bool s95_ovf(dsched_task_t *t)
{
    g95.calls++;
    ex_unguarded_begin();
    bool freed = t->state == DSCHED_ST_FREE;
    ex_unguarded_end();
    if (t == g95.v && (g95.dead || freed)) {
        g95.bad++;
    }
    return true;
}
static void s95_dead(dsched_task_t *t) { if (t == g95.v) { g95.dead = true; } }
static const dsched_hooks_t s95_hooks = { .task_dead = s95_dead, .stack_overflow = s95_ovf };

static void s95_victim(void *x)
{
    (void)x;
    sim_work(5);
    dsched_stack_fault();
    dsched_port_switch_request();
    for (;;) {
        sim_work(100);
    }
}
static void s95_other(void *x)
{
    (void)x;
    sim_work(3);
    (void)dsched_task_delete(g95.v);
    g95.dead = true;
}

static void s95_init(void)
{
    memset(&g95, 0, sizeof g95);
    dsched_task_t *svc = ex_obj(sizeof(dsched_task_t));
    if (dsched_service_start(svc, ex_stack(), SIM_STACK_BYTES, "svc") != 0) {
        sim_report("scenario: no service");
    }
    g95.v = spawn("fault", s95_victim, NULL, 10, 0);
    spawn("other", s95_other, NULL, 12, C1);
}
static void s95_setup(void) { s95_init(); }

static const char *s95_final(void)
{
    return g95.bad == 0 && g95.calls <= 1 ? NULL : "the stack-overflow hook was called twice, or for a task already handed back";
}

/* ----------------------------------------------------------------------- 96: a stolen task shares the idle core with its equal */

static struct { unsigned n[2]; } g96;

static void s96_hog(void *x) { (void)x; for (;;) { sim_work(2500); } }
static void s96_any(void *x) { unsigned i = (unsigned)(uintptr_t)x; for (;;) { sim_work(2500); g96.n[i]++; } }

static void s96_setup(void)
{
    memset(&g96, 0, sizeof g96);
    spawn("hog", s96_hog, NULL, 20, 0);
    for (uintptr_t i = 0; i < 2; i++) {
        dsched_task_cfg_t c;
        memset(&c, 0, sizeof c);
        c.name = "any";
        c.entry = s96_any;
        c.arg = (void *)i;
        c.level = 10;
        c.policy = DSCHED_RR;
        c.core = 0;
        c.allowed = (uint8_t)((1u << NC) - 1u);
        if (sim_spawn_cfg(&c) == NULL) {
            sim_report("scenario: no any task");
        }
    }
}
static const char *s96_final(void)
{
    return g96.n[0] > 0u && g96.n[1] > 0u ? NULL : "of two equal any tasks beside a busy home core, one never ran on the idle core";
}

/* ------------------------------------------------------- 97: an event group's batch cut by the delete of a waiter */

#define S97_N 10u
static struct { dsched_evgrp_t *g; dsched_task_t *w[S97_N]; unsigned ret; bool deleted; } g97;

static void s97_wait(void *x) { (void)x; (void)dsched_evgrp_wait(g97.g, 1u, false, false, DSCHED_FOREVER, NULL); g97.ret++; for (;;) { dsched_sleep_us(100000); } }
static void s97_set(void *x) { (void)x; sim_work(2); (void)dsched_evgrp_set(g97.g, 1u, NULL); }
static void s97_del(void *x) { (void)x; sim_work(3); if (dsched_task_delete(g97.w[S97_N - 1u]) == 0) { g97.deleted = true; } }

static void s97_setup(void)
{
    memset(&g97, 0, sizeof g97);
    g97.g = ex_obj(sizeof *g97.g);
    dsched_evgrp_init(g97.g);
    dsched_task_t *svc = ex_obj(sizeof(dsched_task_t));
    if (dsched_service_start(svc, ex_stack(), SIM_STACK_BYTES, "svc") != 0) {
        sim_report("scenario: no service");
    }
    for (unsigned i = 0; i < S97_N; i++) {
        g97.w[i] = spawn("w", s97_wait, NULL, 5, 0);
    }
    spawn("set", s97_set, NULL, 9, 0);
    spawn("del", s97_del, NULL, 12, C1);
}
static const char *s97_final(void)
{
    unsigned want = S97_N - (g97.deleted ? 1u : 0u);
    return g97.ret == want || g97.ret == want + 1u ? NULL : "a waiter of the event group was not woken, or woken twice";
}

#define SC(i, nm, cores, lim, ex, hk, acc) \
    { nm, cores, lim, acc, ex, hk, s##i##_setup, s##i##_final, 0, false, false }
/* The same, with kernel code taking `kc` microseconds per locked section, so that a timer can come due inside a call. */
#define SCK(i, nm, cores, lim, ex, hk, acc, kc) \
    { nm, cores, lim, acc, ex, hk, s##i##_setup, s##i##_final, kc, false, false }
/* The same with kernel cost, for `full` only. */
#define SCKF(i, nm, cores, lim, ex, hk, acc, kc) \
    { nm, cores, lim, acc, ex, hk, s##i##_setup, s##i##_final, kc, true, false }
/* A variant that only `full` runs. */
#define SCF(i, nm, cores, lim, ex, hk, acc) \
    { nm, cores, lim, acc, ex, hk, s##i##_setup, s##i##_final, 0, true, false }
/* The same as SC, for a scenario whose bound-2 search needs more than the ordinary budget of `fast`. */
#define SCL(i, nm, cores, lim, ex, hk, acc) \
    { nm, cores, lim, acc, ex, hk, s##i##_setup, s##i##_final, 0, false, true }

const ex_scenario_t ex_scenarios[] = {
    SC(1,  "01 give against block",                    1, 3000, true,  NULL, true),
    SC(2,  "02 give against timeout",                  1, 4000, true,  NULL, true),
    SC(3,  "03 interrupt give against block",          1, 3000, true,  NULL, true),
    SC(4,  "04 two givers and two takers",             1, 3000, true,  NULL, true),
    SC(5,  "05 suspend, wake and resume",              1, 3000, true,  NULL, true),
    SC(6,  "06 delete of running, blocked, timing out", 1, 3000, true,  NULL, false),
    SCL(7, "07 self-delete and storage reuse",         1, 6000, false, &s7_hooks, false),
    SC(8,  "08 contended mutex, waiter times out",     1, 6000, false, NULL, true),
    SC(9,  "09 two-mutex chain across cores",          1, 4000, false, NULL, true),
    SC(10, "10 steal against home choice",             2, 3000, true,  NULL, true),
    SC(11, "11 idle entry against directed interrupt", 1, 3000, true,  NULL, true),
    SC(12, "12 timer stop, expiry and restart",        1, 5000, true,  NULL, false),
    SC(13, "13 budget end against block and unlock",   1, 10000, false, NULL, true),
    SC(14, "14 queue with deletes",                    1, 3000, false, NULL, false),
    SC(15, "15 event group, one waiter times out",     1, 4000, false, NULL, true),
    SC(16, "16 ordinary credit after a long sleep",     1, 110000, false, NULL, true),
    SC(17, "17 owner preempted, then boosted",          1, 6000, false, NULL, true),
    SC(18, "18 two mutexes held, one released",         1, 6000, false, NULL, true),
    SC(19, "19 restricted allowed set, idle core outside", 3, 1500, false, NULL, true),
    SC(20, "20 multi-wake against delete of a waiter",  2, 1500, false, NULL, false),
    SCK(21, "21 delete against self-exit",              2, 1500, false, &s21_hooks, false, 1),
    SCK(22, "22 timer stop from the other core",        2, 1500, false, NULL, false, 1),
    SC(23, "23 event group destroyed by its waiter",    2, 1500, false, NULL, false),
    SC(24, "24 two clearing waiters, one set",          2, 1500, false, NULL, false),
    SC(25, "25 token for a waiter deleted before it runs", 2, 1500, false, NULL, false),
    SC(26, "26 timer freed in its own callback",        2, 1500, false, NULL, false),
    SCK(27, "27 stack-overflow hook against delete and reuse", 2, 1500, false, &s27_hooks, false, 1),
    SC(28, "28 any task preempted at home",             2, 2500, false, NULL, true),
    SC(29, "29 two any tasks woken in a row",           3, 2500, false, NULL, true),
    SC(30, "30 mutex handed to a waiter that is deleted", 2, 1500, false, NULL, false),
    SCF(31, "31 the same with a lower waiter",            2, 1500, false, NULL, false),
    SC(32, "32 the same with a higher waiter",           2, 1500, false, NULL, false),
    SC(33, "33 mutex handed to a waiter that is suspended", 2, 1500, false, NULL, false),
    SCF(34, "34 the same with a lower waiter",            2, 1500, false, NULL, false),
    SCF(35, "35 the same with a higher waiter",           2, 1500, false, NULL, false),
    SC(36, "36 token handed to a waiter that is deleted", 2, 1500, false, NULL, false),
    SCF(37, "37 the same with another waiter",            2, 1500, false, NULL, false),
    SC(38, "38 token handed to a waiter that is suspended", 2, 1500, false, NULL, false),
    SCF(39, "39 the same with another waiter",            2, 1500, false, NULL, false),
    SC(40, "40 queue item handed to a waiter that is deleted", 2, 1500, false, NULL, false),
    SCF(41, "41 the same with another waiter",            2, 1500, false, NULL, false),
    SC(42, "42 queue item handed to a waiter that is suspended", 2, 1500, false, NULL, false),
    SCF(43, "43 the same with another waiter",            2, 1500, false, NULL, false),
    SCKF(44, "44 mutex handed to a deleted waiter, kernel cost", 2, 1500, false, NULL, false, 1),
    SCKF(45, "45 mutex handed to a suspended waiter, kernel cost", 2, 1500, false, NULL, false, 1),
    SC(46, "46 delete against self-exit, aligned, no cost", 2, 1500, false, &s46_hooks, false),
    SCK(47, "47 delete against self-exit, aligned, with cost", 2, 1500, false, &s46_hooks, false, 1),
    SCKF(48, "48 delete against self-exit, a core stalled for 25 us", 2, 1500, false, &s46_hooks, false, 25),
    SCKF(49, "49 mutex handed to a deleted waiter, a core stalled for 25 us", 2, 1500, false, NULL, false, 25),
    SC(50, "50 mutex deleted, stopper on the other core", 2, 1500, false, NULL, false),
    SCF(51, "51 mutex deleted, a lower waiter too, stopper on the other core", 2, 1500, false, NULL, false),
    SCF(52, "52 mutex deleted, a higher waiter too, stopper on the other core", 2, 1500, false, NULL, false),
    SCF(53, "53 mutex suspended, stopper on the other core", 2, 1500, false, NULL, false),
    SCF(54, "54 mutex suspended, a lower waiter too, stopper on the other core", 2, 1500, false, NULL, false),
    SCF(55, "55 mutex suspended, a higher waiter too, stopper on the other core", 2, 1500, false, NULL, false),
    SC(56, "56 token deleted, stopper on the other core", 2, 1500, false, NULL, false),
    SCF(57, "57 token deleted, a lower waiter too, stopper on the other core", 2, 1500, false, NULL, false),
    SCF(58, "58 token suspended, stopper on the other core", 2, 1500, false, NULL, false),
    SCF(59, "59 token suspended, a lower waiter too, stopper on the other core", 2, 1500, false, NULL, false),
    SCF(60, "60 queue item deleted, stopper on the other core", 2, 1500, false, NULL, false),
    SCF(61, "61 queue item deleted, a lower waiter too, stopper on the other core", 2, 1500, false, NULL, false),
    SCF(62, "62 queue item suspended, stopper on the other core", 2, 1500, false, NULL, false),
    SCF(63, "63 queue item suspended, a lower waiter too, stopper on the other core", 2, 1500, false, NULL, false),
    SCKF(64, "64 mutex deleted, stopper on the victim's core, kernel cost", 2, 1500, false, NULL, false, 1),
    SCKF(65, "65 mutex deleted, a lower waiter too, stopper on the victim's core, kernel cost", 2, 1500, false, NULL, false, 1),
    SCKF(66, "66 mutex deleted, a higher waiter too, stopper on the victim's core, kernel cost", 2, 1500, false, NULL, false, 1),
    SCKF(67, "67 mutex suspended, stopper on the victim's core, kernel cost", 2, 1500, false, NULL, false, 1),
    SCKF(68, "68 mutex suspended, a lower waiter too, stopper on the victim's core, kernel cost", 2, 1500, false, NULL, false, 1),
    SCKF(69, "69 mutex suspended, a higher waiter too, stopper on the victim's core, kernel cost", 2, 1500, false, NULL, false, 1),
    SCKF(70, "70 token deleted, stopper on the victim's core, kernel cost", 2, 1500, false, NULL, false, 1),
    SCKF(71, "71 token deleted, a lower waiter too, stopper on the victim's core, kernel cost", 2, 1500, false, NULL, false, 1),
    SCKF(72, "72 token suspended, stopper on the victim's core, kernel cost", 2, 1500, false, NULL, false, 1),
    SCKF(73, "73 token suspended, a lower waiter too, stopper on the victim's core, kernel cost", 2, 1500, false, NULL, false, 1),
    SCKF(74, "74 queue item deleted, stopper on the victim's core, kernel cost", 2, 1500, false, NULL, false, 1),
    SCKF(75, "75 queue item deleted, a lower waiter too, stopper on the victim's core, kernel cost", 2, 1500, false, NULL, false, 1),
    SCKF(76, "76 queue item suspended, stopper on the victim's core, kernel cost", 2, 1500, false, NULL, false, 1),
    SCKF(77, "77 queue item suspended, a lower waiter too, stopper on the victim's core, kernel cost", 2, 1500, false, NULL, false, 1),
    SCK(78, "78 mutex deleted, stopper on the other core, kernel cost", 2, 1500, false, NULL, false, 1),
    SCKF(79, "79 mutex deleted, a lower waiter too, stopper on the other core, kernel cost", 2, 1500, false, NULL, false, 1),
    SCKF(80, "80 mutex deleted, a higher waiter too, stopper on the other core, kernel cost", 2, 1500, false, NULL, false, 1),
    SCKF(81, "81 mutex suspended, stopper on the other core, kernel cost", 2, 1500, false, NULL, false, 1),
    SCKF(82, "82 mutex suspended, a lower waiter too, stopper on the other core, kernel cost", 2, 1500, false, NULL, false, 1),
    SCKF(83, "83 mutex suspended, a higher waiter too, stopper on the other core, kernel cost", 2, 1500, false, NULL, false, 1),
    SCK(84, "84 token deleted, stopper on the other core, kernel cost", 2, 1500, false, NULL, false, 1),
    SCKF(85, "85 token deleted, a lower waiter too, stopper on the other core, kernel cost", 2, 1500, false, NULL, false, 1),
    SCKF(86, "86 token suspended, stopper on the other core, kernel cost", 2, 1500, false, NULL, false, 1),
    SCKF(87, "87 token suspended, a lower waiter too, stopper on the other core, kernel cost", 2, 1500, false, NULL, false, 1),
    SCK(88, "88 queue item deleted, stopper on the other core, kernel cost", 2, 1500, false, NULL, false, 1),
    SCKF(89, "89 queue item deleted, a lower waiter too, stopper on the other core, kernel cost", 2, 1500, false, NULL, false, 1),
    SCKF(90, "90 queue item suspended, stopper on the other core, kernel cost", 2, 1500, false, NULL, false, 1),
    SCKF(91, "91 queue item suspended, a lower waiter too, stopper on the other core, kernel cost", 2, 1500, false, NULL, false, 1),
    SCK(92, "92 event group, waiter suspended from the other core, kernel cost", 2, 1500, false, NULL, false, 1),
    SCKF(93, "93 event group, a lower waiter too, suspended from the other core, kernel cost", 2, 1500, false, NULL, false, 1),
    SCK(94, "94 event group, waiter suspended from its own core, kernel cost", 2, 1500, false, NULL, false, 1),
    SCK(95, "95 stack fault of a task against a delete from the other core", 2, 1500, false, &s95_hooks, false, 1),
    SC(96, "96 a stolen task shares the idle core with its equal", 2, 40000, false, NULL, false),
    SCF(97, "97 event group batch cut by the delete of a waiter", 2, 1500, false, NULL, false),
};
const unsigned ex_scenario_count = sizeof ex_scenarios / sizeof ex_scenarios[0];
