/*
 * osal_conformance_suite.c — the tests of ADR 050's "OSAL-05: the backend
 * contract". One OSAL_TEST per clause aspect; the clause id is the first
 * argument. This file includes only duneos/osal.h (through the runner header)
 * so it is backend-neutral.
 */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "osal_conformance.h"

#define PRIO_HELPER 2

static osal_task_t spawn(const char *name, osal_task_func_t fn, void *arg, uint8_t prio, int core)
{
    osal_task_t h = NULL;
    osal_task_config_t cfg = {
        .name = name, .func = fn, .arg = arg, .stack_size = OSAL_CONF_STACK,
        .priority = prio, .core_id = core,
    };
    OSAL_CHECK_INT(osal_task_create(&cfg, &h), 0);
    return h;
}

static osal_task_t spawn_any(const char *name, osal_task_func_t fn, void *arg)
{
    return spawn(name, fn, arg, PRIO_HELPER, OSAL_CORE_ANY);
}

/* --- C1 ---------------------------------------------------------------- */

typedef struct {
    volatile int ran;
    volatile int seen;
} arg_probe_t;

static void arg_task(void *raw)
{
    arg_probe_t *p = raw;
    p->seen = 42;
    p->ran = 1;
    osal_task_delete(NULL);
}

OSAL_TEST(C1, portable, create_runs_task_with_arg)
{
    arg_probe_t p = { 0, 0 };
    spawn_any("c1", arg_task, &p);
    OSAL_CHECK(osal_conf_wait_flag(&p.ran, 1000));
    OSAL_CHECK_INT(p.seen, 42);
}

OSAL_TEST(C1, portable, create_refuses_a_missing_function)
{
    osal_task_t h = NULL;
    osal_task_config_t cfg = { .name = "c1", .func = NULL, .stack_size = OSAL_CONF_STACK,
                               .priority = PRIO_HELPER, .core_id = OSAL_CORE_ANY };
    OSAL_CHECK_INT(osal_task_create(&cfg, &h), -EINVAL);
    OSAL_CHECK_INT(osal_task_create(NULL, &h), -EINVAL);
}

/* --- C2 ---------------------------------------------------------------- */

typedef struct {
    osal_sem_t      sem;
    osal_queue_t    queue;
    volatile int    started;
    volatile int    ran_after;
    volatile int    counter;
} victim_t;

static void sem_victim(void *raw)
{
    victim_t *v = raw;
    osal_task_sem();
    v->started = 1;
    osal_sem_take(v->sem, OSAL_WAIT_FOREVER);
    v->ran_after = 1;
    osal_task_suspend(NULL);
}

static void queue_victim(void *raw)
{
    victim_t *v = raw;
    int item;
    v->started = 1;
    osal_queue_receive(v->queue, &item, OSAL_WAIT_FOREVER);
    v->ran_after = 1;
    osal_task_suspend(NULL);
}

static void sleep_victim(void *raw)
{
    victim_t *v = raw;
    v->started = 1;
    osal_delay_ms(600000);
    v->ran_after = 1;
    osal_task_suspend(NULL);
}

static void counting_victim(void *raw)
{
    victim_t *v = raw;
    osal_task_sem();
    v->started = 1;
    for (;;) {
        v->counter++;
        osal_delay_ms(2);
    }
}

static void yielding_victim(void *raw)
{
    victim_t *v = raw;
    v->started = 1;
    for (;;) {
        v->counter++;
        osal_task_yield();
    }
}

OSAL_TEST(C2, portable, delete_task_blocked_in_sem_take)
{
    victim_t v = { .sem = osal_sem_create_binary() };
    unsigned released = osal_conf_task_sem_released();
    osal_task_t h = spawn_any("c2sem", sem_victim, &v);
    OSAL_CHECK(osal_conf_wait_flag(&v.started, 1000));
    osal_delay_ms(30);
    osal_task_delete(h);
    OSAL_CHECK_INT(osal_conf_task_sem_released() - released, 1);
    osal_sem_give(v.sem);
    osal_delay_ms(60);
    OSAL_CHECK_INT(v.ran_after, 0);
    OSAL_CHECK_INT(osal_conf_task_sem_released() - released, 1);
    osal_sem_destroy(v.sem);
}

OSAL_TEST(C2, portable, delete_task_blocked_in_queue_receive)
{
    victim_t v = { .queue = osal_queue_create(2, sizeof(int)) };
    osal_task_t h = spawn_any("c2q", queue_victim, &v);
    OSAL_CHECK(osal_conf_wait_flag(&v.started, 1000));
    osal_delay_ms(30);
    osal_task_delete(h);
    int item = 7;
    osal_queue_send(v.queue, &item, 0);
    osal_delay_ms(60);
    OSAL_CHECK_INT(v.ran_after, 0);
    osal_queue_destroy(v.queue);
}

OSAL_TEST(C2, portable, delete_sleeping_task_returns_promptly)
{
    victim_t v = { 0 };
    osal_task_t h = spawn_any("c2sleep", sleep_victim, &v);
    OSAL_CHECK(osal_conf_wait_flag(&v.started, 1000));
    osal_delay_ms(30);
    uint32_t t0 = osal_uptime_ms();
    osal_task_delete(h);
    OSAL_CHECK(osal_uptime_ms() - t0 < 2000);
    OSAL_CHECK_INT(v.ran_after, 0);
}

OSAL_TEST(C2, portable, delete_suspended_task)
{
    victim_t v = { 0 };
    unsigned released = osal_conf_task_sem_released();
    osal_task_t h = spawn_any("c2susp", counting_victim, &v);
    OSAL_CHECK(osal_conf_wait_flag(&v.started, 1000));
    osal_delay_ms(20);
    osal_task_suspend(h);
    osal_delay_ms(60);
    osal_task_delete(h);
    OSAL_CHECK_INT(osal_conf_task_sem_released() - released, 1);
    int after_delete = v.counter;
    osal_delay_ms(60);
    OSAL_CHECK_INT(v.counter, after_delete);
    OSAL_CHECK_INT(osal_conf_task_sem_released() - released, 1);
}

OSAL_TEST(C2, portable, delete_running_task_stops_it)
{
    victim_t v = { 0 };
    osal_task_t h = spawn_any("c2run", yielding_victim, &v);
    OSAL_CHECK(osal_conf_wait_flag(&v.started, 1000));
    osal_delay_ms(20);
    osal_task_delete(h);
    int after_delete = v.counter;
    osal_delay_ms(60);
    OSAL_CHECK_INT(v.counter, after_delete);
}

#if OSAL_NUM_CORES >= 2
static void spinning_victim(void *raw)
{
    victim_t *v = raw;
    v->started = 1;
    for (;;) {
        v->counter++;
    }
}

OSAL_TEST(C2, scheduler, delete_busy_task_on_the_other_core)
{
    victim_t v = { 0 };
    osal_task_t h = spawn("c2core", spinning_victim, &v, PRIO_HELPER, OSAL_NUM_CORES - 1);
    OSAL_CHECK(osal_conf_wait_flag(&v.started, 1000));
    osal_delay_ms(20);
    osal_task_delete(h);
    int after_delete = v.counter;
    osal_delay_ms(60);
    OSAL_CHECK_INT(v.counter, after_delete);
}
#endif

/* --- C3 ---------------------------------------------------------------- */

typedef struct {
    volatile int before;
    volatile int after;
    bool         use_own_handle;
} exit_probe_t;

static void self_exit_task(void *raw)
{
    exit_probe_t *p = raw;
    p->before = 1;
    osal_task_delete(p->use_own_handle ? osal_task_current() : NULL);
    p->after = 1;
}

OSAL_TEST(C3, portable, self_delete_with_null_never_returns)
{
    exit_probe_t p = { 0, 0, false };
    spawn_any("c3null", self_exit_task, &p);
    OSAL_CHECK(osal_conf_wait_flag(&p.before, 1000));
    osal_delay_ms(60);
    OSAL_CHECK_INT(p.after, 0);
}

OSAL_TEST(C3, portable, self_delete_with_own_handle_never_returns)
{
    exit_probe_t p = { 0, 0, true };
    spawn_any("c3own", self_exit_task, &p);
    OSAL_CHECK(osal_conf_wait_flag(&p.before, 1000));
    osal_delay_ms(60);
    OSAL_CHECK_INT(p.after, 0);
}

OSAL_TEST(C3, portable, self_deleting_tasks_can_be_created_again_and_again)
{
    for (int i = 0; i < 20; i++) {
        arg_probe_t p = { 0, 0 };
        spawn_any("c3loop", arg_task, &p);
        OSAL_CHECK(osal_conf_wait_flag(&p.ran, 1000));
    }
}

/* --- C4 ---------------------------------------------------------------- */

typedef struct {
    volatile int stage;
    volatile int counter;
} susp_t;

static void self_suspend_task(void *raw)
{
    susp_t *s = raw;
    s->stage = 1;
    osal_task_suspend(NULL);
    s->stage = 2;
    osal_task_delete(NULL);
}

static void ticking_task(void *raw)
{
    susp_t *s = raw;
    s->stage = 1;
    for (;;) {
        s->counter++;
        osal_delay_ms(2);
    }
}

OSAL_TEST(C4, portable, suspend_null_blocks_until_resumed)
{
    susp_t s = { 0, 0 };
    osal_task_t h = spawn_any("c4self", self_suspend_task, &s);
    OSAL_CHECK(osal_conf_wait_flag(&s.stage, 1000));
    osal_delay_ms(100);
    OSAL_CHECK_INT(s.stage, 1);
    osal_task_resume(h);
    for (int i = 0; i < 1000 && s.stage != 2; i++) {
        osal_delay_ms(1);
    }
    OSAL_CHECK_INT(s.stage, 2);
}

OSAL_TEST(C4, portable, suspend_does_not_nest)
{
    susp_t s = { 0, 0 };
    osal_task_t h = spawn_any("c4nest", ticking_task, &s);
    OSAL_CHECK(osal_conf_wait_flag(&s.stage, 1000));
    osal_task_resume(h);
    osal_delay_ms(20);
    int running = s.counter;
    OSAL_CHECK(running > 0);

    osal_task_suspend(h);
    osal_task_suspend(h);
    osal_delay_ms(60);
    int frozen = s.counter;
    osal_delay_ms(60);
    OSAL_CHECK_INT(s.counter, frozen);

    osal_task_resume(h);
    osal_delay_ms(60);
    OSAL_CHECK(s.counter > frozen);
    osal_task_delete(h);
}

/* --- C5, C6 ------------------------------------------------------------ */

OSAL_TEST(C5, portable, priority_range_reaches_seven_and_the_top_level_runs)
{
    OSAL_CHECK(osal_max_priority() >= 7);
    arg_probe_t p = { 0, 0 };
    spawn("c5top", arg_task, &p, (uint8_t)osal_max_priority(), OSAL_CORE_ANY);
    OSAL_CHECK(osal_conf_wait_flag(&p.ran, 1000));
}

typedef struct {
    volatile int stop;
    volatile int low_done;
    volatile int low_spins;
    osal_sem_t   hi_ran;
} prio_t;

static void low_busy_task(void *raw)
{
    prio_t *p = raw;
    while (!p->stop) {
        p->low_spins++;
    }
    p->low_done = 1;
    osal_task_delete(NULL);
}

static void high_task(void *raw)
{
    prio_t *p = raw;
    osal_delay_ms(20);
    osal_sem_give(p->hi_ran);
    osal_task_delete(NULL);
}

OSAL_TEST(C5, scheduler, higher_priority_preempts_a_busy_lower_one)
{
    prio_t p = { .hi_ran = osal_sem_create_binary() };
    spawn("c5low", low_busy_task, &p, 1, 0);
    osal_delay_ms(10);
    spawn("c5hi", high_task, &p, 3, 0);
    OSAL_CHECK_INT(osal_sem_take(p.hi_ran, 1000), 0);
    p.stop = 1;
    OSAL_CHECK(osal_conf_wait_flag(&p.low_done, 1000));
    osal_sem_destroy(p.hi_ran);
}

typedef struct {
    volatile int stop;
    volatile int done;
    volatile long spins;
} slice_t;

static void slice_task(void *raw)
{
    slice_t *s = raw;
    while (!s->stop) {
        s->spins++;
    }
    s->done = 1;
    osal_task_delete(NULL);
}

OSAL_TEST(C6, scheduler, equal_priority_tasks_share_the_core)
{
    slice_t a = { 0, 0, 0 }, b = { 0, 0, 0 };
    spawn("c6a", slice_task, &a, PRIO_HELPER, 0);
    spawn("c6b", slice_task, &b, PRIO_HELPER, 0);
    osal_delay_ms(200);
    OSAL_CHECK(a.spins > 0);
    OSAL_CHECK(b.spins > 0);
    a.stop = 1;
    b.stop = 1;
    OSAL_CHECK(osal_conf_wait_flag(&a.done, 1000));
    OSAL_CHECK(osal_conf_wait_flag(&b.done, 1000));
}

/* --- C7 ---------------------------------------------------------------- */

OSAL_TEST(C7, portable, isr_subset_works_and_reports_task_context)
{
    OSAL_CHECK(!osal_in_isr());

    osal_sem_t s = osal_sem_create_binary();
    bool woken = true;
    OSAL_CHECK_INT(osal_sem_give_from_isr(s, &woken), 0);
    OSAL_CHECK(!woken);
    OSAL_CHECK_INT(osal_sem_take(s, 0), 0);
    osal_sem_destroy(s);

    osal_queue_t q = osal_queue_create(2, sizeof(int));
    int in = 5, out = 0;
    woken = true;
    OSAL_CHECK_INT(osal_queue_send_from_isr(q, &in, &woken), 0);
    OSAL_CHECK(!woken);
    OSAL_CHECK_INT(osal_queue_receive(q, &out, 0), 0);
    OSAL_CHECK_INT(out, 5);
    osal_queue_destroy(q);

    osal_evgrp_t g = osal_evgrp_create();
    woken = true;
    OSAL_CHECK_INT(osal_evgrp_set_from_isr(g, 0x4, &woken), 0);
    OSAL_CHECK(!woken);
    uint32_t bits = 0;
    OSAL_CHECK_INT(osal_evgrp_get(g, &bits), 0);
    OSAL_CHECK_INT(bits, 0x4);
    osal_evgrp_destroy(g);

    osal_spinlock_t lock = OSAL_SPINLOCK_INIT;
    osal_critical_enter_isr(&lock);
    osal_critical_exit_isr(&lock);
    osal_yield_from_isr(false);
    OSAL_CHECK(osal_core_id() >= 0);
}

OSAL_TEST(C7, portable, isr_give_past_the_maximum_is_overflow)
{
    osal_sem_t s = osal_sem_create_binary();
    OSAL_CHECK_INT(osal_sem_give_from_isr(s, NULL), 0);
    OSAL_CHECK_INT(osal_sem_give_from_isr(s, NULL), -EOVERFLOW);
    osal_sem_destroy(s);
}

/* --- C8, C18 ----------------------------------------------------------- */

typedef struct {
    osal_sem_t      sem;
    volatile uint32_t fired_at[8];
    volatile int    fired;
    volatile int    in_isr_seen;
    volatile int    stop;
} timer_probe_t;

static void timer_cb(void *raw)
{
    timer_probe_t *p = raw;
    if (p->stop) {
        return;
    }
    if (p->fired < 8) {
        p->fired_at[p->fired] = osal_uptime_ms();
    }
    p->fired++;
    if (osal_in_isr()) {
        p->in_isr_seen = 1;
    }
    osal_sem_give(p->sem);
}

OSAL_TEST(C8, portable, one_shot_timer_fires_once_in_a_task_not_early)
{
    timer_probe_t p = { .sem = osal_sem_create_binary() };
    osal_timer_t t = osal_timer_create("c8once", 40, false, timer_cb, &p);
    OSAL_CHECK(t != NULL);
    uint32_t t0 = osal_uptime_ms();
    OSAL_CHECK_INT(osal_timer_start(t), 0);
    OSAL_CHECK_INT(osal_sem_take(p.sem, 2000), 0);
    OSAL_CHECK(p.fired_at[0] - t0 >= 39);
    OSAL_CHECK_INT(p.in_isr_seen, 0);
    osal_delay_ms(120);
    OSAL_CHECK_INT(p.fired, 1);
    osal_sem_destroy(p.sem);
}

OSAL_TEST(C8, portable, auto_reload_timer_repeats_at_its_period)
{
    /* No timer-stop call exists: the timer outlives the test, so its state does too. */
    static timer_probe_t p;
    p.sem = osal_sem_create_counting(16, 0);
    osal_timer_t t = osal_timer_create("c8auto", 25, true, timer_cb, &p);
    OSAL_CHECK(t != NULL);
    OSAL_CHECK_INT(osal_timer_start(t), 0);
    osal_delay_ms(220);
    p.stop = 1;
    OSAL_CHECK(p.fired >= 3);
    for (int i = 1; i < p.fired && i < 8; i++) {
        OSAL_CHECK(p.fired_at[i] - p.fired_at[i - 1] >= 24);
    }
}

typedef struct {
    volatile int fired;
    volatile uint32_t at;
} utimer_probe_t;

static void utimer_cb(void *raw)
{
    utimer_probe_t *p = raw;
    p->at = osal_uptime_ms();
    p->fired++;
}

OSAL_TEST(C8, portable, utimer_stop_cancels_and_start_rearms)
{
    utimer_probe_t p = { 0, 0 };
    osal_utimer_t t = osal_utimer_create("c8u", utimer_cb, &p);
    OSAL_CHECK(t != NULL);
    OSAL_CHECK_INT(osal_utimer_stop(t), 0);

    OSAL_CHECK_INT(osal_utimer_start_once(t, 80000), 0);
    OSAL_CHECK_INT(osal_utimer_stop(t), 0);
    osal_delay_ms(150);
    OSAL_CHECK_INT(p.fired, 0);

    uint32_t t0 = osal_uptime_ms();
    OSAL_CHECK_INT(osal_utimer_start_once(t, 600000), 0);
    OSAL_CHECK_INT(osal_utimer_start_once(t, 30000), 0);
    OSAL_CHECK(osal_conf_wait_flag(&p.fired, 1000));
    osal_delay_ms(100);
    OSAL_CHECK_INT(p.fired, 1);
    OSAL_CHECK(p.at - t0 >= 29);
    OSAL_CHECK(p.at - t0 < 500);
    osal_utimer_destroy(t);
}

OSAL_TEST(C18, portable, timers_are_late_never_early_while_the_caller_sleeps)
{
    utimer_probe_t p = { 0, 0 };
    osal_utimer_t t = osal_utimer_create("c18", utimer_cb, &p);
    uint32_t t0 = osal_uptime_ms();
    OSAL_CHECK_INT(osal_utimer_start_once(t, 50000), 0);
    osal_delay_ms(200);
    OSAL_CHECK_INT(p.fired, 1);
    OSAL_CHECK(p.at - t0 >= 49);
    osal_utimer_destroy(t);
}

OSAL_TEST(C18, portable, the_clock_runs_across_a_sleep)
{
    uint32_t t0 = osal_uptime_ms();
    osal_delay_ms(60);
    uint32_t dt = osal_uptime_ms() - t0;
    OSAL_CHECK(dt >= 59);
    OSAL_CHECK(dt < 2000);
}

/* --- C19 --------------------------------------------------------------- */

static void idle_noop(void) {}

OSAL_TEST(C19, portable, the_idle_hook_registers_or_says_it_has_no_idle_task)
{
    int rc = osal_idle_hook_register(idle_noop);
    OSAL_CHECK(rc == 0 || rc == -EBUSY || rc == -ENOTSUP);
}

OSAL_TEST(C19, portable, a_second_idle_hook_is_refused_not_swapped_in)
{
    int first = osal_idle_hook_register(idle_noop);
    OSAL_CHECK(first == 0 || first == -EBUSY || first == -ENOTSUP);
    OSAL_CHECK_INT(osal_idle_hook_register(idle_noop), first == -ENOTSUP ? -ENOTSUP : -EBUSY);
}

/* --- C9 ---------------------------------------------------------------- */

OSAL_TEST(C9, portable, sections_nest_per_lock_and_across_locks)
{
    osal_spinlock_t a = OSAL_SPINLOCK_INIT;
    osal_spinlock_t b = OSAL_SPINLOCK_INIT;
    volatile int depth = 0;
    osal_critical_enter(&a);
    osal_critical_enter(&a);
    osal_critical_enter(&b);
    depth = 3;
    osal_critical_exit(&b);
    osal_critical_exit(&a);
    osal_critical_exit(&a);
    OSAL_CHECK_INT(depth, 3);
}

typedef struct {
    osal_spinlock_t lock;
    volatile uint32_t shared;
    volatile int done;
} crit_t;

#define CRIT_ROUNDS 20000

static void crit_task(void *raw)
{
    crit_t *c = raw;
    for (int i = 0; i < CRIT_ROUNDS; i++) {
        osal_critical_enter(&c->lock);
        uint32_t v = c->shared;
        c->shared = v + 1;
        osal_critical_exit(&c->lock);
    }
    osal_critical_enter(&c->lock);
    c->done++;
    osal_critical_exit(&c->lock);
    osal_task_delete(NULL);
}

OSAL_TEST(C9, portable, a_section_excludes_other_tasks)
{
    crit_t c = { .lock = OSAL_SPINLOCK_INIT };
    spawn_any("c9a", crit_task, &c);
    spawn_any("c9b", crit_task, &c);
    for (int i = 0; i < 5000 && c.done < 2; i++) {
        osal_delay_ms(1);
    }
    OSAL_CHECK_INT(c.done, 2);
    OSAL_CHECK_INT(c.shared, 2 * CRIT_ROUNDS);
}

/* --- C10 --------------------------------------------------------------- */

typedef struct {
    osal_mutex_t  m;
    osal_rmutex_t rm;
    osal_sem_t    go;
    osal_sem_t    done;
    volatile int  try1, unl1, try2, unl2, timed, timed2;
    volatile uint32_t timed_ms;
} lock_probe_t;

static void mutex_helper(void *raw)
{
    lock_probe_t *p = raw;
    osal_sem_take(p->go, OSAL_WAIT_FOREVER);
    p->try1 = osal_mutex_trylock(p->m);
    p->unl1 = osal_mutex_unlock(p->m);
    osal_sem_give(p->done);
    osal_sem_take(p->go, OSAL_WAIT_FOREVER);
    p->try2 = osal_mutex_trylock(p->m);
    p->unl2 = osal_mutex_unlock(p->m);
    osal_sem_give(p->done);
    osal_task_delete(NULL);
}

OSAL_TEST(C10, portable, mutex_owner_rules)
{
    lock_probe_t p = { .m = osal_mutex_create(), .go = osal_sem_create_binary(),
                       .done = osal_sem_create_binary() };
    spawn_any("c10m", mutex_helper, &p);

    OSAL_CHECK_INT(osal_mutex_lock(p.m), 0);
    osal_sem_give(p.go);
    OSAL_CHECK_INT(osal_sem_take(p.done, 2000), 0);
    OSAL_CHECK_INT(p.try1, -EBUSY);
    OSAL_CHECK_INT(p.unl1, -EPERM);

    OSAL_CHECK_INT(osal_mutex_unlock(p.m), 0);
    OSAL_CHECK_INT(osal_mutex_unlock(p.m), -EPERM);

    osal_sem_give(p.go);
    OSAL_CHECK_INT(osal_sem_take(p.done, 2000), 0);
    OSAL_CHECK_INT(p.try2, 0);
    OSAL_CHECK_INT(p.unl2, 0);

    osal_mutex_destroy(p.m);
    osal_sem_destroy(p.go);
    osal_sem_destroy(p.done);
}

static void rmutex_helper(void *raw)
{
    lock_probe_t *p = raw;
    osal_sem_take(p->go, OSAL_WAIT_FOREVER);
    uint32_t t0 = osal_uptime_ms();
    p->timed = osal_rmutex_lock(p->rm, 40);
    p->timed_ms = osal_uptime_ms() - t0;
    p->unl1 = osal_rmutex_unlock(p->rm);
    osal_sem_give(p->done);
    osal_sem_take(p->go, OSAL_WAIT_FOREVER);
    p->timed2 = osal_rmutex_lock(p->rm, 1000);
    if (p->timed2 == 0) {
        osal_rmutex_unlock(p->rm);
    }
    osal_sem_give(p->done);
    osal_task_delete(NULL);
}

OSAL_TEST(C10, portable, recursive_mutex_depth_timeout_and_owner)
{
    lock_probe_t p = { .rm = osal_rmutex_create(), .go = osal_sem_create_binary(),
                       .done = osal_sem_create_binary() };
    spawn_any("c10r", rmutex_helper, &p);

    OSAL_CHECK_INT(osal_rmutex_lock(p.rm, 0), 0);
    OSAL_CHECK_INT(osal_rmutex_lock(p.rm, 0), 0);
    OSAL_CHECK_INT(osal_rmutex_lock(p.rm, OSAL_WAIT_FOREVER), 0);

    osal_sem_give(p.go);
    OSAL_CHECK_INT(osal_sem_take(p.done, 2000), 0);
    OSAL_CHECK_INT(p.timed, -ETIMEDOUT);
    OSAL_CHECK(p.timed_ms >= 39);
    OSAL_CHECK_INT(p.unl1, -EPERM);

    OSAL_CHECK_INT(osal_rmutex_unlock(p.rm), 0);
    OSAL_CHECK_INT(osal_rmutex_unlock(p.rm), 0);
    osal_sem_give(p.go);
    osal_delay_ms(20);
    OSAL_CHECK_INT(osal_rmutex_unlock(p.rm), 0);
    OSAL_CHECK_INT(osal_sem_take(p.done, 2000), 0);
    OSAL_CHECK_INT(p.timed2, 0);
    OSAL_CHECK_INT(osal_rmutex_unlock(p.rm), -EPERM);

    osal_rmutex_destroy(p.rm);
    osal_sem_destroy(p.go);
    osal_sem_destroy(p.done);
}

/* --- C11 --------------------------------------------------------------- */

typedef struct {
    osal_sem_t   sem;
    volatile int woke;
} waiter_t;

static void sem_waiter(void *raw)
{
    waiter_t *w = raw;
    osal_sem_take(w->sem, OSAL_WAIT_FOREVER);
    w->woke++;
    osal_task_suspend(NULL);
}

OSAL_TEST(C11, portable, binary_starts_empty_and_counting_saturates)
{
    osal_sem_t b = osal_sem_create_binary();
    OSAL_CHECK_INT(osal_sem_take(b, 0), -ETIMEDOUT);
    OSAL_CHECK_INT(osal_sem_give(b), 0);
    OSAL_CHECK_INT(osal_sem_give(b), -EOVERFLOW);
    OSAL_CHECK_INT(osal_sem_take(b, 0), 0);
    osal_sem_destroy(b);

    osal_sem_t c = osal_sem_create_counting(3, 2);
    OSAL_CHECK_INT(osal_sem_give(c), 0);
    OSAL_CHECK_INT(osal_sem_give(c), -EOVERFLOW);
    OSAL_CHECK_INT(osal_sem_take(c, 0), 0);
    OSAL_CHECK_INT(osal_sem_take(c, 0), 0);
    OSAL_CHECK_INT(osal_sem_take(c, 0), 0);
    OSAL_CHECK_INT(osal_sem_take(c, 0), -ETIMEDOUT);
    osal_sem_destroy(c);
}

OSAL_TEST(C11, portable, a_give_wakes_at_most_one_waiter)
{
    waiter_t w = { .sem = osal_sem_create_counting(4, 0) };
    osal_task_t a = spawn_any("c11a", sem_waiter, &w);
    osal_task_t b = spawn_any("c11b", sem_waiter, &w);
    osal_delay_ms(40);
    OSAL_CHECK_INT(osal_sem_give(w.sem), 0);
    osal_delay_ms(80);
    OSAL_CHECK_INT(w.woke, 1);
    OSAL_CHECK_INT(osal_sem_give(w.sem), 0);
    osal_delay_ms(80);
    OSAL_CHECK_INT(w.woke, 2);
    osal_task_delete(a);
    osal_task_delete(b);
    osal_sem_destroy(w.sem);
}

/* --- C12 --------------------------------------------------------------- */

OSAL_TEST(C12, portable, queue_is_fifo_copies_and_front_jumps_the_line)
{
    osal_queue_t q = osal_queue_create(3, sizeof(int));
    int v = 1;
    OSAL_CHECK_INT(osal_queue_send(q, &v, 0), 0);
    v = 2;
    OSAL_CHECK_INT(osal_queue_send(q, &v, 0), 0);
    v = 3;
    OSAL_CHECK_INT(osal_queue_send(q, &v, 0), 0);
    v = 99;
    OSAL_CHECK_INT(osal_queue_send(q, &v, 0), -ETIMEDOUT);

    int out = 0;
    OSAL_CHECK_INT(osal_queue_receive(q, &out, 0), 0);
    OSAL_CHECK_INT(out, 1);
    v = 9;
    OSAL_CHECK_INT(osal_queue_send_front(q, &v, 0), 0);
    OSAL_CHECK_INT(osal_queue_receive(q, &out, 0), 0);
    OSAL_CHECK_INT(out, 9);
    OSAL_CHECK_INT(osal_queue_receive(q, &out, 0), 0);
    OSAL_CHECK_INT(out, 2);
    OSAL_CHECK_INT(osal_queue_receive(q, &out, 0), 0);
    OSAL_CHECK_INT(out, 3);
    OSAL_CHECK_INT(osal_queue_receive(q, &out, 10), -ETIMEDOUT);
    osal_queue_destroy(q);
}

OSAL_TEST(C12, portable, queue_copies_the_item_at_send_time)
{
    typedef struct { int a; char s[8]; } item_t;
    osal_queue_t q = osal_queue_create(2, sizeof(item_t));
    item_t in = { 7, "abc" };
    OSAL_CHECK_INT(osal_queue_send(q, &in, 0), 0);
    in.a = 8;
    memset(in.s, 'z', sizeof(in.s));
    item_t out;
    memset(&out, 0, sizeof(out));
    OSAL_CHECK_INT(osal_queue_receive(q, &out, 0), 0);
    OSAL_CHECK_INT(out.a, 7);
    OSAL_CHECK_INT(strcmp(out.s, "abc"), 0);
    osal_queue_destroy(q);
}

OSAL_TEST(C12, portable, event_group_bits_wait_any_all_and_clear)
{
    osal_evgrp_t g = osal_evgrp_create();
    uint32_t bits = 0;
    OSAL_CHECK_INT(osal_evgrp_set(g, 0x1), 0);
    OSAL_CHECK_INT(osal_evgrp_wait(g, 0x3, false, false, 0, &bits), 0);
    OSAL_CHECK_INT(osal_evgrp_wait(g, 0x3, false, true, 10, &bits), -ETIMEDOUT);
    OSAL_CHECK_INT(osal_evgrp_set(g, 0x2), 0);
    OSAL_CHECK_INT(osal_evgrp_wait(g, 0x3, true, true, 0, &bits), 0);
    OSAL_CHECK_INT(bits, 0x3);
    OSAL_CHECK_INT(osal_evgrp_get(g, &bits), 0);
    OSAL_CHECK_INT(bits, 0);
    OSAL_CHECK_INT(osal_evgrp_set(g, 0x01000000u), -EINVAL);
    OSAL_CHECK_INT(osal_evgrp_clear(g, 0x01000000u), -EINVAL);
    osal_evgrp_destroy(g);
}

/* --- C13, C14 ---------------------------------------------------------- */

typedef struct {
    volatile int done;
    volatile uint32_t high_water;
} stack_probe_t;

static void stack_task(void *raw)
{
    stack_probe_t *p = raw;
    p->high_water = osal_task_stack_high_water(osal_task_current());
    p->done = 1;
    osal_task_delete(NULL);
}

OSAL_TEST(C13, portable, high_water_is_in_bytes_or_unknown)
{
    stack_probe_t p = { 0, 0 };
    spawn_any("c13", stack_task, &p);
    OSAL_CHECK(osal_conf_wait_flag(&p.done, 1000));
    OSAL_CHECK(p.high_water != 0);
    OSAL_CHECK(p.high_water == UINT32_MAX || p.high_water <= OSAL_CONF_STACK);
}

static int         g_overflow_calls;
static osal_task_t g_overflow_task;
static const char *g_overflow_name;

static bool overflow_handler_true(osal_task_t task, const char *name)
{
    g_overflow_calls++;
    g_overflow_task = task;
    g_overflow_name = name;
    return true;
}

static bool overflow_handler_false(osal_task_t task, const char *name)
{
    (void)task;
    (void)name;
    g_overflow_calls++;
    return false;
}

OSAL_TEST(C14, portable, the_overflow_handler_can_be_set_replaced_and_removed)
{
    osal_task_t self = osal_task_current();
    g_overflow_calls = 0;

    osal_set_stack_overflow_handler(overflow_handler_true);
    OSAL_CHECK(osal_conf_overflow_dispatch(self, "c14task"));
    OSAL_CHECK_INT(g_overflow_calls, 1);
    OSAL_CHECK(g_overflow_task == self);
    OSAL_CHECK(g_overflow_name != NULL && strcmp(g_overflow_name, "c14task") == 0);

    osal_set_stack_overflow_handler(overflow_handler_false);
    OSAL_CHECK(!osal_conf_overflow_dispatch(self, "c14task"));
    OSAL_CHECK_INT(g_overflow_calls, 2);

    osal_set_stack_overflow_handler(NULL);
    OSAL_CHECK(!osal_conf_overflow_dispatch(self, "c14task"));
    OSAL_CHECK_INT(g_overflow_calls, 2);
}

/* --- C15 --------------------------------------------------------------- */

OSAL_TEST(C15, portable, delays_and_timeouts_last_at_least_the_request)
{
    uint32_t t0 = osal_uptime_ms();
    osal_delay_ms(40);
    OSAL_CHECK(osal_uptime_ms() - t0 >= 39);

    osal_sem_t s = osal_sem_create_binary();
    t0 = osal_uptime_ms();
    OSAL_CHECK_INT(osal_sem_take(s, 40), -ETIMEDOUT);
    OSAL_CHECK(osal_uptime_ms() - t0 >= 39);
    osal_sem_destroy(s);

    osal_queue_t q = osal_queue_create(1, sizeof(int));
    int out;
    t0 = osal_uptime_ms();
    OSAL_CHECK_INT(osal_queue_receive(q, &out, 40), -ETIMEDOUT);
    OSAL_CHECK(osal_uptime_ms() - t0 >= 39);
    osal_queue_destroy(q);

    osal_evgrp_t g = osal_evgrp_create();
    t0 = osal_uptime_ms();
    OSAL_CHECK_INT(osal_evgrp_wait(g, 0x1, false, false, 40, NULL), -ETIMEDOUT);
    OSAL_CHECK(osal_uptime_ms() - t0 >= 39);
    osal_evgrp_destroy(g);
}

OSAL_TEST(C15, portable, uptime_never_goes_back_and_ticks_round_trip)
{
    uint32_t prev = osal_uptime_ms();
    for (int i = 0; i < 20; i++) {
        uint32_t now = osal_uptime_ms();
        OSAL_CHECK(now >= prev);
        prev = now;
        osal_delay_ms(1);
    }
    OSAL_CHECK(osal_ms_to_ticks(OSAL_WAIT_FOREVER) == OSAL_WAIT_FOREVER);
    OSAL_CHECK(osal_ticks_to_ms(OSAL_WAIT_FOREVER) == OSAL_WAIT_FOREVER);
    OSAL_CHECK_INT(osal_ms_to_ticks(0), 0);

    uint32_t hz = osal_ms_to_ticks(1000);
    OSAL_CHECK(hz > 0);
    uint32_t tick_ms = (1000u + hz - 1u) / (hz ? hz : 1u);
    uint32_t back = osal_ticks_to_ms(osal_ms_to_ticks(100));
    OSAL_CHECK(back <= 100);
    OSAL_CHECK(back + tick_ms >= 100);
}

/* --- C16 --------------------------------------------------------------- */

typedef struct {
    volatile int done;
    osal_sem_t   first;
    osal_sem_t   again;
    bool         usable;
} tls_probe_t;

static void tls_task(void *raw)
{
    tls_probe_t *p = raw;
    p->first = osal_task_sem();
    p->again = osal_task_sem();
    p->usable = p->first && osal_sem_give(p->first) == 0 && osal_sem_take(p->first, 0) == 0;
    p->done = 1;
    osal_task_suspend(NULL);
}

OSAL_TEST(C16, portable, task_sem_is_one_per_task_and_survives_other_deletes)
{
    tls_probe_t a = { 0, NULL, NULL, false }, b = { 0, NULL, NULL, false };
    unsigned released = osal_conf_task_sem_released();
    osal_task_t ha = spawn_any("c16a", tls_task, &a);
    osal_task_t hb = spawn_any("c16b", tls_task, &b);
    OSAL_CHECK(osal_conf_wait_flag(&a.done, 1000));
    OSAL_CHECK(osal_conf_wait_flag(&b.done, 1000));
    OSAL_CHECK(a.first != NULL && a.first == a.again && a.usable);
    OSAL_CHECK(b.first != NULL && b.first == b.again && b.usable);
    OSAL_CHECK(a.first != b.first);

    osal_sem_t mine = osal_task_sem();
    OSAL_CHECK(mine != NULL && mine == osal_task_sem());
    OSAL_CHECK(mine != a.first && mine != b.first);

    osal_task_delete(ha);
    OSAL_CHECK_INT(osal_conf_task_sem_released() - released, 1);
    OSAL_CHECK_INT(osal_sem_give(mine), 0);
    OSAL_CHECK_INT(osal_sem_take(mine, 0), 0);
    osal_task_delete(hb);
    OSAL_CHECK_INT(osal_conf_task_sem_released() - released, 2);

    tls_probe_t c = { 0, NULL, NULL, false };
    osal_task_t hc = spawn_any("c16c", tls_task, &c);
    OSAL_CHECK(osal_conf_wait_flag(&c.done, 1000));
    OSAL_CHECK(c.usable);
    osal_task_delete(hc);
}

/* --- C17 --------------------------------------------------------------- */

typedef struct {
    volatile int ran;
    volatile int core;
} core_probe_t;

static void core_task(void *raw)
{
    core_probe_t *p = raw;
    p->core = osal_core_id();
    p->ran = 1;
    osal_task_delete(NULL);
}

OSAL_TEST(C17, portable, core_zero_and_any_are_valid)
{
    core_probe_t any = { 0, -1 }, zero = { 0, -1 };
    OSAL_CHECK(osal_core_id() >= 0 && osal_core_id() < OSAL_NUM_CORES);
    spawn("c17any", core_task, &any, PRIO_HELPER, OSAL_CORE_ANY);
    spawn("c17zero", core_task, &zero, PRIO_HELPER, 0);
    OSAL_CHECK(osal_conf_wait_flag(&any.ran, 1000));
    OSAL_CHECK(osal_conf_wait_flag(&zero.ran, 1000));
    OSAL_CHECK(any.core >= 0 && any.core < OSAL_NUM_CORES);
    OSAL_CHECK_INT(zero.core, 0);
}

OSAL_TEST(C17, portable, a_core_beyond_the_count_falls_back_to_any)
{
    core_probe_t p = { 0, -1 };
    osal_task_t h = NULL;
    osal_task_config_t cfg = {
        .name = "c17far", .func = core_task, .arg = &p, .stack_size = OSAL_CONF_STACK,
        .priority = PRIO_HELPER, .core_id = OSAL_NUM_CORES,
    };
    OSAL_CHECK_INT(osal_task_create(&cfg, &h), 0);
    OSAL_CHECK(osal_conf_wait_flag(&p.ran, 1000));
    OSAL_CHECK(p.core >= 0 && p.core < OSAL_NUM_CORES);
}

#if OSAL_NUM_CORES >= 2
OSAL_TEST(C17, scheduler, a_task_pinned_to_the_last_core_runs_there)
{
    core_probe_t p = { 0, -1 };
    spawn("c17last", core_task, &p, PRIO_HELPER, OSAL_NUM_CORES - 1);
    OSAL_CHECK(osal_conf_wait_flag(&p.ran, 1000));
    OSAL_CHECK_INT(p.core, OSAL_NUM_CORES - 1);
}
#endif

/* --- C20, C21 ---------------------------------------------------------- */

typedef struct {
    volatile int stage;
    osal_sem_t   sem;
} blocked_t;

static void blocked_taker(void *raw)
{
    blocked_t *b = raw;
    b->stage = 1;
    osal_sem_take(b->sem, OSAL_WAIT_FOREVER);
    b->stage = 2;
    for (;;) {
        osal_task_suspend(NULL);
    }
}

OSAL_TEST(C20, portable, a_stopped_task_runs_nothing_when_suspend_returns)
{
    victim_t v = { 0 };
    osal_task_t h = spawn_any("c20stop", yielding_victim, &v);
    OSAL_CHECK(osal_conf_wait_flag(&v.started, 1000));
    osal_delay_ms(20);
    osal_task_suspend(h);
    int at_return = v.counter;
    osal_delay_ms(80);
    OSAL_CHECK_INT(v.counter, at_return);

    osal_task_resume(h);
    osal_delay_ms(60);
    OSAL_CHECK(v.counter > at_return);
    osal_task_delete(h);
}

static void busy_between_calls_victim(void *raw)
{
    victim_t *v = raw;
    osal_task_sem();
    v->started = 1;
    for (;;) {
        const uint32_t from = osal_uptime_ms();
        while (osal_uptime_ms() - from < 15) {
        }
        v->counter++;
        osal_task_yield();
    }
}

/* The victim spends 15 ms between two OSAL calls: a stop that returned at once would
 * leave it running to the end of that stretch, and its counter would still move. */
OSAL_TEST(C20, portable, a_task_busy_between_os_calls_has_stopped_when_suspend_returns)
{
    victim_t v = { 0 };
    osal_task_t h = spawn_any("c20spin", busy_between_calls_victim, &v);
    OSAL_CHECK(osal_conf_wait_flag(&v.started, 1000));
    osal_delay_ms(5);
    osal_task_suspend(h);
    int at_return = v.counter;
    osal_delay_ms(60);
    OSAL_CHECK_INT(v.counter, at_return);
    osal_task_resume(h);
    osal_delay_ms(60);
    OSAL_CHECK(v.counter > at_return);
    osal_task_delete(h);
}

OSAL_TEST(C20, portable, a_task_stopped_in_a_delay_is_deleted_at_once)
{
    victim_t v = { 0 };
    unsigned released = osal_conf_task_sem_released();
    osal_task_t h = spawn_any("c20delay", counting_victim, &v);
    OSAL_CHECK(osal_conf_wait_flag(&v.started, 1000));
    osal_delay_ms(20);
    osal_task_suspend(h);
    int at_return = v.counter;
    osal_task_delete(h);
    OSAL_CHECK_INT(osal_conf_task_sem_released() - released, 1);
    osal_delay_ms(40);
    OSAL_CHECK_INT(v.counter, at_return);
}

OSAL_TEST(C20, portable, a_task_blocked_in_a_wait_is_stopped_and_can_be_resumed)
{
    blocked_t b = { 0, NULL };
    b.sem = osal_sem_create_binary();
    OSAL_CHECK(b.sem != NULL);
    osal_task_t h = spawn_any("c20block", blocked_taker, &b);
    OSAL_CHECK(osal_conf_wait_flag(&b.stage, 1000));
    osal_delay_ms(20);

    osal_task_suspend(h);
    OSAL_CHECK_INT(osal_sem_give(b.sem), 0);
    osal_delay_ms(60);
    OSAL_CHECK_INT(b.stage, 1);

    osal_task_resume(h);
    for (int i = 0; i < 1000 && b.stage != 2; i++) {
        osal_delay_ms(1);
    }
    OSAL_CHECK_INT(b.stage, 2);
    osal_task_delete(h);
    osal_sem_destroy(b.sem);
}

OSAL_TEST(C20, portable, suspending_a_task_already_suspended_returns)
{
    susp_t s = { 0, 0 };
    osal_task_t h = spawn_any("c20twice", self_suspend_task, &s);
    OSAL_CHECK(osal_conf_wait_flag(&s.stage, 1000));
    osal_delay_ms(40);
    osal_task_suspend(h);
    OSAL_CHECK_INT(s.stage, 1);
    osal_task_resume(h);
    for (int i = 0; i < 1000 && s.stage != 2; i++) {
        osal_delay_ms(1);
    }
    OSAL_CHECK_INT(s.stage, 2);
}

#if OSAL_NUM_CORES >= 2
OSAL_TEST(C20, scheduler, a_busy_task_on_the_other_core_is_off_when_suspend_returns)
{
    victim_t v = { 0 };
    osal_task_t h = spawn("c20core", spinning_victim, &v, PRIO_HELPER, OSAL_NUM_CORES - 1);
    OSAL_CHECK(osal_conf_wait_flag(&v.started, 1000));
    osal_delay_ms(20);
    osal_task_suspend(h);
    int at_return = v.counter;
    for (int i = 0; i < 100; i++) {
        OSAL_CHECK_INT(v.counter, at_return);
    }
    osal_task_resume(h);
    osal_delay_ms(40);
    OSAL_CHECK(v.counter > at_return);
    osal_task_delete(h);
}
#endif

typedef struct {
    volatile int payload[8];
    osal_sem_t   sem;
    osal_queue_t queue;
    volatile int ok;
} publish_t;

static void publisher(void *raw)
{
    publish_t *p = raw;
    for (int i = 0; i < 8; i++) {
        p->payload[i] = 100 + i;
    }
    osal_sem_give(p->sem);
    osal_task_suspend(NULL);
}

OSAL_TEST(C21, portable, a_give_publishes_the_writes_made_before_it)
{
    publish_t p = { { 0 }, NULL, NULL, 0 };
    p.sem = osal_sem_create_binary();
    OSAL_CHECK(p.sem != NULL);
    osal_task_t h = spawn_any("c21give", publisher, &p);
    OSAL_CHECK_INT(osal_sem_take(p.sem, 2000), 0);
    int sum = 0;
    for (int i = 0; i < 8; i++) {
        sum += p.payload[i];
    }
    OSAL_CHECK_INT(sum, 8 * 100 + 28);
    osal_task_delete(h);
    osal_sem_destroy(p.sem);
}

/* --- the calls the driver purge added (OSAL-05D) ------------------------- */

typedef struct {
    osal_mutex_t m;
    osal_sem_t   held;
    osal_sem_t   release;
} holder_t;

static void mutex_holder(void *raw)
{
    holder_t *h = raw;
    osal_mutex_lock(h->m);
    osal_sem_give(h->held);
    osal_sem_take(h->release, OSAL_WAIT_FOREVER);
    osal_mutex_unlock(h->m);
    osal_task_delete(NULL);
}

OSAL_TEST(C10, portable, a_timed_lock_times_out_then_succeeds_once_released)
{
    holder_t h = { osal_mutex_create(), osal_sem_create_binary(), osal_sem_create_binary() };
    OSAL_CHECK(h.m && h.held && h.release);
    OSAL_CHECK_INT(osal_mutex_lock_timeout(h.m, 10), 0);
    OSAL_CHECK_INT(osal_mutex_unlock(h.m), 0);

    spawn_any("c10timed", mutex_holder, &h);
    OSAL_CHECK_INT(osal_sem_take(h.held, 2000), 0);

    uint32_t t0 = osal_uptime_ms();
    OSAL_CHECK_INT(osal_mutex_lock_timeout(h.m, 30), -ETIMEDOUT);
    uint32_t waited = osal_uptime_ms() - t0;
    OSAL_CHECK(waited >= 29 && waited < 1000);
    OSAL_CHECK_INT(osal_mutex_lock_timeout(h.m, 0), -ETIMEDOUT);

    osal_sem_give(h.release);
    OSAL_CHECK_INT(osal_mutex_lock_timeout(h.m, 2000), 0);
    OSAL_CHECK_INT(osal_mutex_unlock(h.m), 0);
    OSAL_CHECK_INT(osal_mutex_lock_timeout(NULL, 1), -EINVAL);
    osal_delay_ms(20);
    osal_mutex_destroy(h.m);
    osal_sem_destroy(h.held);
    osal_sem_destroy(h.release);
}

OSAL_TEST(C11, portable, a_static_binary_semaphore_starts_empty_and_gives_once)
{
    static osal_static_sem_t storage;
    OSAL_CHECK(osal_sem_create_binary_static(NULL) == NULL);
    osal_sem_t s = osal_sem_create_binary_static(&storage);
    OSAL_CHECK(s != NULL);
    OSAL_CHECK_INT(osal_sem_take(s, 0), -ETIMEDOUT);
    OSAL_CHECK_INT(osal_sem_give(s), 0);
    OSAL_CHECK_INT(osal_sem_give(s), -EOVERFLOW);
    OSAL_CHECK_INT(osal_sem_take(s, 0), 0);
    OSAL_CHECK_INT(osal_sem_take(s, 0), -ETIMEDOUT);
}

static timer_probe_t *s_static_probe;

static void static_timer_cb(void *arg)
{
    timer_cb(arg == NULL ? s_static_probe : arg);
}

OSAL_TEST(C8, portable, a_static_timer_fires_and_starts_from_the_isr_form)
{
    static osal_static_timer_t storage;
    timer_probe_t p = { .sem = osal_sem_create_binary() };
    s_static_probe = &p;
    OSAL_CHECK(osal_timer_create_static("c8static", 20, false, static_timer_cb, NULL) == NULL);
    osal_timer_t t = osal_timer_create_static("c8static", 20, false, static_timer_cb, &storage);
    OSAL_CHECK(t != NULL);

    bool woken = true;
    uint32_t t0 = osal_uptime_ms();
    OSAL_CHECK_INT(osal_timer_start_from_isr(t, &woken), 0);
    OSAL_CHECK_INT(osal_sem_take(p.sem, 2000), 0);
    OSAL_CHECK(p.fired_at[0] - t0 >= 19);
    OSAL_CHECK_INT(p.fired, 1);
    OSAL_CHECK_INT(osal_timer_start_from_isr(t, NULL), 0);
    OSAL_CHECK_INT(osal_sem_take(p.sem, 2000), 0);
    OSAL_CHECK_INT(osal_timer_start_from_isr(NULL, &woken), -EINVAL);
    osal_sem_destroy(p.sem);
}

OSAL_TEST(C9, portable, the_safe_section_nests_with_the_task_section_and_excludes)
{
    osal_spinlock_t lock = OSAL_SPINLOCK_INIT;
    osal_critical_enter_safe(&lock);
    osal_critical_enter(&lock);
    osal_critical_exit(&lock);
    osal_critical_exit_safe(&lock);
    osal_critical_enter_safe(&lock);
    osal_critical_exit_safe(&lock);
    OSAL_CHECK(!osal_in_isr());
}
