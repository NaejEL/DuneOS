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

#define C2_CORE_ROUNDS 30

/* Many short rounds: a delete that returns while the victim still runs a few instructions is a
 * race of microseconds, so one round sees it rarely. */
OSAL_TEST(C2, scheduler, delete_busy_task_on_the_other_core)
{
    for (int round = 0; round < C2_CORE_ROUNDS; round++) {
        victim_t v = { 0 };
        osal_task_t h = spawn("c2core", spinning_victim, &v, PRIO_HELPER, OSAL_NUM_CORES - 1);
        OSAL_CHECK(osal_conf_wait_flag(&v.started, 1000));
        osal_delay_ms(3);
        osal_task_delete(h);
        int after_delete = v.counter;
        osal_delay_ms(3);
        OSAL_CHECK_INT(v.counter, after_delete);
    }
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
    uint32_t t0 = osal_uptime_ms();
    OSAL_CHECK_INT(osal_timer_start(t), 0);
    osal_delay_ms(220);
    p.stop = 1;
    const int most = (int)((osal_uptime_ms() - t0 + 1u) / 25u);      /* 8, or more when the host held this task back */
    /* The clause bounds the callbacks from both sides. Not ahead: the n-th callback comes no earlier than n periods after the start
     * (less one tick), so a late callback that shortens the next gap can bunch two but never add one, and 220 ms hold 8. Not lost:
     * a loaded host may delay a callback, never drop the schedule, so most of the 8 are there. The gap between two callbacks is not
     * checked: a timer re-arms from its deadline, so the gap that follows a late callback is shorter by the lateness. */
    OSAL_CHECK(p.fired >= 5);
    OSAL_CHECK(p.fired <= most);
    for (int i = 0; i < p.fired && i < 8; i++) {
        OSAL_CHECK(p.fired_at[i] - t0 >= (uint32_t)(25 * (i + 1) - 1));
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

OSAL_TEST(C8, portable, utimer_periodic_repeats_until_stopped_or_started_once)
{
    utimer_probe_t p = { 0, 0 };
    osal_utimer_t t = osal_utimer_create("c8p", utimer_cb, &p);
    OSAL_CHECK_INT(osal_utimer_start_periodic(t, 0), -EINVAL);
    uint32_t t0 = osal_uptime_ms();
    OSAL_CHECK_INT(osal_utimer_start_periodic(t, 25000), 0);
    osal_delay_ms(220);
    OSAL_CHECK_INT(osal_utimer_stop(t), 0);
    int fired = p.fired;
    OSAL_CHECK(fired >= 5);
    OSAL_CHECK((uint32_t)fired <= (osal_uptime_ms() - t0) / 25 + 1);
    osal_delay_ms(100);
    OSAL_CHECK(p.fired <= fired + 1);

    osal_delay_ms(30);
    p.fired = 0;
    OSAL_CHECK_INT(osal_utimer_start_periodic(t, 400000), 0);
    OSAL_CHECK_INT(osal_utimer_start_once(t, 20000), 0);
    osal_delay_ms(200);
    OSAL_CHECK_INT(p.fired, 1);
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
    __atomic_add_fetch(&w->woke, 1, __ATOMIC_SEQ_CST);
    osal_task_suspend(NULL);
}

/* Long enough for a loaded PC: at the end of it a wake is lost, not late. */
#define WAKE_LIMIT_MS 10000

static int woken(const waiter_t *w, int want)
{
    const uint32_t t0 = osal_uptime_ms();
    while (w->woke < want && osal_uptime_ms() - t0 < WAKE_LIMIT_MS) {
        osal_delay_ms(1);
    }
    return w->woke;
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
    OSAL_CHECK_INT(woken(&w, 1), 1);
    osal_delay_ms(80);
    OSAL_CHECK_INT(w.woke, 1);
    OSAL_CHECK_INT(osal_sem_give(w.sem), 0);
    OSAL_CHECK_INT(woken(&w, 2), 2);
    OSAL_CHECK_INT(osal_sem_take(w.sem, 0), -ETIMEDOUT);     /* a task woken without a token would leave one */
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
    OSAL_CHECK_INT(osal_queue_count(q), 2);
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
    OSAL_CHECK(s == (osal_sem_t)&storage);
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

/* --- The clauses on two cores (OSAL-05, on-target conformance) -----------------
 * The runner's task sits on core 0; the helper of each test is pinned to the last core. With one
 * core both are the same core, so every test below also runs, and means something, on the
 * host backends; with two it is the cross-core case. */

#define NEAR_CORE 0
#define FAR_CORE  (OSAL_NUM_CORES - 1)

#define OSAL_CONF_SMALL_STACK 4096u

static osal_task_t spawn_small(const char *name, osal_task_func_t fn, void *arg, int core)
{
    osal_task_t h = NULL;
    osal_task_config_t cfg = {
        .name = name, .func = fn, .arg = arg, .stack_size = OSAL_CONF_SMALL_STACK,
        .priority = PRIO_HELPER, .core_id = core,
    };
    OSAL_CHECK_INT(osal_task_create(&cfg, &h), 0);
    return h;
}

typedef struct {
    osal_sem_t   ping;
    osal_sem_t   pong;
    volatile int rounds;
    volatile int core;
    volatile int stop;
} pingpong_t;

static void pong_task(void *raw)
{
    pingpong_t *p = raw;
    p->core = osal_core_id();
    while (osal_sem_take(p->ping, OSAL_WAIT_FOREVER) == 0 && !p->stop) {
        p->rounds++;
        osal_sem_give(p->pong);
    }
    osal_task_suspend(NULL);
}

#define PINGPONG_ROUNDS 200

OSAL_TEST(C11, portable, a_give_wakes_a_waiter_on_the_other_core_every_time)
{
    pingpong_t p = { .ping = osal_sem_create_binary(), .pong = osal_sem_create_binary() };
    OSAL_CHECK(p.ping && p.pong);
    osal_task_t h = spawn_small("c11far", pong_task, &p, FAR_CORE);

    int answered = 0;
    for (int i = 0; i < PINGPONG_ROUNDS; i++) {
        OSAL_CHECK_INT(osal_sem_give(p.ping), 0);
        if (osal_sem_take(p.pong, 1000) != 0) {
            break;
        }
        answered++;
    }
    OSAL_CHECK_INT(answered, PINGPONG_ROUNDS);
    OSAL_CHECK_INT(p.rounds, PINGPONG_ROUNDS);
    OSAL_CHECK_INT(p.core, FAR_CORE);

    p.stop = 1;
    osal_sem_give(p.ping);
    osal_delay_ms(20);
    osal_task_delete(h);
    osal_sem_destroy(p.ping);
    osal_sem_destroy(p.pong);
}

static volatile int s_wakes_stop;

static void wakes_task(void *raw)
{
    waiter_t *w = raw;
    while (osal_sem_take(w->sem, OSAL_WAIT_FOREVER) == 0 && !s_wakes_stop) {
        __atomic_add_fetch(&w->woke, 1, __ATOMIC_SEQ_CST);
    }
    osal_task_suspend(NULL);
}

volatile uint32_t osal_conf_wakes_late;
volatile uint32_t osal_conf_wakes_worst_ms;

#define WAKES_STEPS 300
#define WAKES_BURST 3000

typedef struct {
    waiter_t     *w;
    volatile int  given;
    volatile int  refused;
    volatile int  seen;
    volatile int  done;
} giver_t;

/* A give at a time, both waiters asleep; then without a pause, so that a give meets a task on its way to sleep. */
static void wakes_giver(void *raw)
{
    giver_t *g = raw;
    int n = g->w->woke;
    const int steps = n + WAKES_STEPS;
    while (n < steps) {
        const uint32_t t0 = osal_uptime_ms();
        n++;
        g->refused += osal_sem_give(g->w->sem) != 0;
        if (woken(g->w, n) != n) {
            break;
        }
        const uint32_t took = osal_uptime_ms() - t0;
        if (took > 20u) {
            osal_conf_wakes_late++;
        }
        if (took > osal_conf_wakes_worst_ms) {
            osal_conf_wakes_worst_ms = took;
        }
    }
    if (n == steps) {
        for (int i = 0; i < WAKES_BURST; i++, n++) {
            g->refused += osal_sem_give(g->w->sem) != 0;
        }
    }
    g->given = n;
    g->seen = woken(g->w, n);
    g->done = 1;
    osal_task_suspend(NULL);
}

/* One waiter on each core, the gives from one core, then from the other. Tokens given and tasks woken are the same
 * number, or a wake was lost or made up. */
OSAL_TEST(C11, portable, gives_and_wakes_are_the_same_number)
{
    s_wakes_stop = 0;
    waiter_t w = { .sem = osal_sem_create_counting(WAKES_BURST, 0) };
    osal_task_t a = spawn_small("c11near", wakes_task, &w, NEAR_CORE);
    osal_task_t b = spawn_small("c11far", wakes_task, &w, FAR_CORE);
    osal_delay_ms(40);

    for (int k = 0; k < 2; k++) {
        giver_t g = { .w = &w };
        osal_task_t h = spawn_small("c11give", wakes_giver, &g, k == 0 ? NEAR_CORE : FAR_CORE);
        for (int i = 0; i < 6000 && !g.done; i++) {
            osal_delay_ms(5);
        }
        OSAL_CHECK_INT(g.done, 1);
        osal_task_delete(h);
        OSAL_CHECK_INT(g.refused, 0);
        OSAL_CHECK_INT(g.given, (k + 1) * (WAKES_STEPS + WAKES_BURST));
        OSAL_CHECK_INT(g.seen, g.given);
        osal_delay_ms(80);
        OSAL_CHECK_INT(w.woke, g.given);
        OSAL_CHECK_INT(osal_sem_take(w.sem, 0), -ETIMEDOUT);
    }

    s_wakes_stop = 1;
    osal_sem_give(w.sem);
    osal_sem_give(w.sem);
    osal_delay_ms(20);
    osal_task_delete(a);
    osal_task_delete(b);
    osal_sem_destroy(w.sem);
}

typedef struct {
    osal_mutex_t      m;
    osal_sem_t        held;
    volatile uint32_t shared;
    volatile int      inside;
    volatile int      violations;
    volatile int      done;
} xmutex_t;

#define XMUTEX_HOLD_MS 40
#define XMUTEX_ROUNDS  3000

static void xmutex_holder(void *raw)
{
    xmutex_t *x = raw;
    osal_mutex_lock(x->m);
    osal_sem_give(x->held);
    osal_delay_ms(XMUTEX_HOLD_MS);
    osal_mutex_unlock(x->m);
    osal_task_suspend(NULL);
}

static void xmutex_worker(void *raw)
{
    xmutex_t *x = raw;
    for (int i = 0; i < XMUTEX_ROUNDS; i++) {
        osal_mutex_lock(x->m);
        if (x->inside) {
            x->violations++;
        }
        x->inside = 1;
        uint32_t v = x->shared;
        for (volatile int k = 0; k < 40; k++) {
        }
        x->shared = v + 1;
        x->inside = 0;
        osal_mutex_unlock(x->m);
    }
    x->done++;
    osal_task_suspend(NULL);
}

OSAL_TEST(C10, portable, a_mutex_held_on_the_other_core_is_handed_over_and_excludes)
{
    xmutex_t x = { .m = osal_mutex_create(), .held = osal_sem_create_binary() };
    OSAL_CHECK(x.m && x.held);
    osal_task_t holder = spawn_small("c10xh", xmutex_holder, &x, FAR_CORE);
    OSAL_CHECK_INT(osal_sem_take(x.held, 2000), 0);

    OSAL_CHECK_INT(osal_mutex_trylock(x.m), -EBUSY);
    uint32_t t0 = osal_uptime_ms();
    OSAL_CHECK_INT(osal_mutex_lock_timeout(x.m, 2000), 0);
    uint32_t waited = osal_uptime_ms() - t0;
    OSAL_CHECK(waited >= XMUTEX_HOLD_MS - 15);
    OSAL_CHECK(waited < 1000);
    OSAL_CHECK_INT(osal_mutex_unlock(x.m), 0);
    osal_task_delete(holder);

    osal_task_t a = spawn_small("c10xa", xmutex_worker, &x, NEAR_CORE);
    osal_task_t b = spawn_small("c10xb", xmutex_worker, &x, FAR_CORE);
    for (int i = 0; i < 5000 && x.done < 2; i++) {
        osal_delay_ms(1);
    }
    OSAL_CHECK_INT(x.done, 2);
    OSAL_CHECK_INT(x.violations, 0);
    OSAL_CHECK_INT(x.shared, 2 * XMUTEX_ROUNDS);
    osal_task_delete(a);
    osal_task_delete(b);
    osal_mutex_destroy(x.m);
    osal_sem_destroy(x.held);
}

typedef struct {
    osal_mutex_t  m;
    osal_rmutex_t rm;
    bool          recursive;
    osal_sem_t    held;
    osal_sem_t    go;
    osal_sem_t    waiter_done;
    volatile int  waiter_rc;
    volatile uint32_t waiter_ms;
    volatile int  hog_stop;
    volatile int  hog_count;
} boost_t;

static void boost_owner(void *raw)
{
    boost_t *b = raw;
    if (b->recursive) {
        osal_rmutex_lock(b->rm, OSAL_WAIT_FOREVER);
    } else {
        osal_mutex_lock(b->m);
    }
    osal_sem_give(b->held);
    osal_sem_take(b->go, OSAL_WAIT_FOREVER);
    if (b->recursive) {
        osal_rmutex_unlock(b->rm);
    } else {
        osal_mutex_unlock(b->m);
    }
    osal_task_suspend(NULL);
}

static void boost_hog(void *raw)
{
    boost_t *b = raw;
    while (!b->hog_stop) {
        b->hog_count++;
    }
    osal_task_suspend(NULL);
}

/* On two cores the hog and the waiter sit near the top of the priorities, the hog just below the
 * waiter, both above every service and driver task of a live system and under the RTOS's own
 * tasks. Nothing a service wakes on the holder's core during the round then makes that core
 * choose again by itself, which would hide a backend that never asks it to: the hog keeps the
 * core against anything lower. The round is short, so the idle and task watchdogs are not
 * reached. On one core the hog stays under the runner, or nothing could give the holder its go. */
#if OSAL_NUM_CORES >= 2
#define BOOST_HOG_PRIO ((uint8_t)(osal_max_priority() - 5))
#else
#define BOOST_HOG_PRIO ((uint8_t)(PRIO_HELPER + 1))
#endif
#define BOOST_WAIT_MS 500
/* A donation must reach the holder's core at once: the holder then runs, unlocks and wakes the waiter within
 * microseconds. A backend that makes the donation and asks nobody leaves the holder where it is until some
 * other event on that core makes it choose again (a task of the system waking there, a tick that rotates
 * equals): whenever that is, the waiter still gets the mutex inside BOOST_WAIT_MS, so only the time it took
 * tells the two apart. A window of the whole wait would let any such event hide the fault; this one is as short
 * as a loaded board allows (the uptime has a millisecond grain). The emulator shares its host with whatever
 * else the machine runs: the longest correct wait measured there on a loaded PC was 9 ms (1 ms on the boards,
 * six boots), so it takes 60 ms; the fault stays caught, since the seeded one is seen on every try that no
 * other event rescues within 60 ms of the 500 ms wait. */
#if defined(OSAL_CONF_EMULATOR)
#define BOOST_PROMPT_MS 60u
#else
#define BOOST_PROMPT_MS 20u
#endif

/* The longest wait of a correct run, for the target's report: the limit above is kept only while this stays far
 * below it. */
volatile uint32_t osal_conf_boost_worst_wait_ms;
volatile uint32_t osal_conf_boost_last_wait_ms;

static int boost_lock(boost_t *b, uint32_t ms)
{
    return b->recursive ? osal_rmutex_lock(b->rm, ms) : osal_mutex_lock_timeout(b->m, ms);
}

static void boost_unlock(boost_t *b)
{
    if (b->recursive) {
        osal_rmutex_unlock(b->rm);
    } else {
        osal_mutex_unlock(b->m);
    }
}

static void boost_waiter(void *raw)
{
    boost_t *b = raw;
    uint32_t t0 = osal_uptime_ms();
    b->waiter_rc = boost_lock(b, BOOST_WAIT_MS);
    b->waiter_ms = osal_uptime_ms() - t0;
    if (b->waiter_rc == 0) {
        boost_unlock(b);
    }
    osal_sem_give(b->waiter_done);
    osal_task_suspend(NULL);
}

static void boost_round(bool recursive)
{
    boost_t b = { .m = recursive ? NULL : osal_mutex_create(),
                  .rm = recursive ? osal_rmutex_create() : NULL, .recursive = recursive,
                  .held = osal_sem_create_binary(), .go = osal_sem_create_binary(),
                  .waiter_done = osal_sem_create_binary(), .waiter_rc = -1 };
    OSAL_CHECK((recursive ? b.rm != NULL : b.m != NULL) && b.held && b.go && b.waiter_done);
    osal_task_t owner = spawn_small("c10bo", boost_owner, &b, FAR_CORE);
    OSAL_CHECK_INT(osal_sem_take(b.held, 2000), 0);

    osal_task_t hog = spawn("c10bh", boost_hog, &b, BOOST_HOG_PRIO, FAR_CORE);
    OSAL_CHECK(osal_conf_wait_flag(&b.hog_count, 1000));
    OSAL_CHECK_INT(osal_sem_give(b.go), 0);

    osal_task_t waiter = spawn("c10bw", boost_waiter, &b, (uint8_t)(BOOST_HOG_PRIO + 1), NEAR_CORE);
    OSAL_CHECK_INT(osal_sem_take(b.waiter_done, BOOST_WAIT_MS + 2000), 0);
    int rc = b.waiter_rc;
    osal_conf_boost_last_wait_ms = b.waiter_ms;
    if (osal_conf_mutex_inherits()) {
        OSAL_CHECK_INT(rc, 0);
        if (b.waiter_ms > osal_conf_boost_worst_wait_ms) {
            osal_conf_boost_worst_wait_ms = b.waiter_ms;
        }
        OSAL_CHECK(b.waiter_ms <= BOOST_PROMPT_MS);
    } else {
        OSAL_CHECK(rc == 0 || rc == -ETIMEDOUT);
    }

    b.hog_stop = 1;
    if (rc != 0) {
        OSAL_CHECK_INT(boost_lock(&b, 2000), 0);
        boost_unlock(&b);
    }
    osal_task_delete(waiter);
    osal_task_delete(hog);
    osal_task_delete(owner);
    if (recursive) {
        osal_rmutex_destroy(b.rm);
    } else {
        osal_mutex_destroy(b.m);
    }
    osal_sem_destroy(b.held);
    osal_sem_destroy(b.go);
    osal_sem_destroy(b.waiter_done);
}

/* The holder is lower than a hog on its own core, so only a donated priority lets it run to
 * its unlock; the waiter, on the other core, gets the mutex within the wait or times out.
 * Both mutex kinds: the recursive one takes the same path through the RTOS. */
OSAL_TEST(C10, scheduler, a_waiter_boosts_a_holder_starved_on_the_holders_core)
{
    boost_round(false);
    boost_round(true);
}

typedef struct {
    uint32_t seq;
    uint32_t check;
    uint8_t  pad[8];
} xitem_t;

typedef struct {
    osal_queue_t      q;
    osal_sem_t        done;
    volatile uint32_t got;
    volatile uint32_t bad;
} xqueue_t;

#define XQUEUE_ITEMS 500

static void xqueue_consumer(void *raw)
{
    xqueue_t *x = raw;
    xitem_t item;
    while (x->got < XQUEUE_ITEMS && osal_queue_receive(x->q, &item, 1000) == 0) {
        if (item.seq != x->got || item.check != ~item.seq || item.pad[7] != 0x5a) {
            x->bad++;
        }
        x->got++;
    }
    osal_sem_give(x->done);
    osal_task_suspend(NULL);
}

OSAL_TEST(C12, portable, a_queue_carries_whole_items_in_order_between_cores)
{
    xqueue_t x = { .q = osal_queue_create(8, sizeof(xitem_t)), .done = osal_sem_create_binary() };
    OSAL_CHECK(x.q && x.done);
    osal_task_t h = spawn_small("c12xq", xqueue_consumer, &x, FAR_CORE);

    for (uint32_t i = 0; i < XQUEUE_ITEMS; i++) {
        xitem_t item = { .seq = i, .check = ~i };
        item.pad[7] = 0x5a;
        OSAL_CHECK_INT(osal_queue_send(x.q, &item, 1000), 0);
        item.seq = 0xdeadbeef;
    }
    OSAL_CHECK_INT(osal_sem_take(x.done, 3000), 0);
    OSAL_CHECK_INT(x.got, XQUEUE_ITEMS);
    OSAL_CHECK_INT(x.bad, 0);

    osal_task_delete(h);
    osal_queue_destroy(x.q);
    osal_sem_destroy(x.done);
}

typedef struct {
    osal_evgrp_t g;
    volatile int rounds;
    volatile int bad;
    volatile int stop;
} xevgrp_t;

#define XEV_ALL    0xFFu
#define XEV_ACK    0x100u
#define XEV_ROUNDS 20

static void xevgrp_waiter(void *raw)
{
    xevgrp_t *x = raw;
    uint32_t bits = 0;
    while (!x->stop) {
        if (osal_evgrp_wait(x->g, XEV_ALL, true, true, 200, &bits) != 0) {
            continue;
        }
        if ((bits & XEV_ALL) != XEV_ALL) {
            x->bad++;
        }
        x->rounds++;
        osal_evgrp_set(x->g, XEV_ACK);
    }
    osal_task_suspend(NULL);
}

OSAL_TEST(C12, portable, event_group_bits_set_on_one_core_release_a_waiter_on_the_other)
{
    xevgrp_t x = { .g = osal_evgrp_create() };
    OSAL_CHECK(x.g != NULL);
    osal_task_t h = spawn_small("c12xe", xevgrp_waiter, &x, FAR_CORE);

    int acked = 0;
    for (int round = 0; round < XEV_ROUNDS; round++) {
        for (int bit = 0; bit < 8; bit++) {
            OSAL_CHECK_INT(osal_evgrp_set(x.g, 1u << bit), 0);
            osal_delay_ms(1);
        }
        uint32_t bits = 0;
        if (osal_evgrp_wait(x.g, XEV_ACK, true, false, 1000, &bits) != 0) {
            break;
        }
        acked++;
    }
    OSAL_CHECK_INT(acked, XEV_ROUNDS);
    OSAL_CHECK_INT(x.rounds, XEV_ROUNDS);
    OSAL_CHECK_INT(x.bad, 0);

    x.stop = 1;
    osal_delay_ms(250);
    osal_task_delete(h);
    osal_evgrp_destroy(x.g);
}

#define XDELETE_CYCLES     30
#define XDELETE_LEAK_BYTES 4096u

OSAL_TEST(C2, portable, a_task_pinned_to_the_last_core_is_gone_and_leaves_nothing_after_each_delete)
{
    /* Static: a victim a broken delete leaves running must not write into a frame that is gone. */
    static victim_t victims[XDELETE_CYCLES];
    osal_mem_info_t before, after;
    memset(victims, 0, sizeof(victims));
    osal_mem_info(OSAL_MEM_INTERNAL, &before);

    for (int i = 0; i < XDELETE_CYCLES; i++) {
        victim_t *v = &victims[i];
        osal_task_t h = spawn_small("c2xd", yielding_victim, v, FAR_CORE);
        OSAL_CHECK(osal_conf_wait_flag(&v->started, 1000));
        osal_delay_ms(3);
        osal_task_delete(h);
        int frozen = v->counter;
        osal_delay_ms(8);
        OSAL_CHECK_INT(v->counter, frozen);
    }

    osal_mem_info(OSAL_MEM_INTERNAL, &after);
    OSAL_CHECK(before.total_free == 0 || after.total_free + XDELETE_LEAK_BYTES >= before.total_free);
}

typedef struct {
    osal_spinlock_t   lock;
    volatile uint32_t shared;
    volatile int      inside;
    volatile int      violations;
    volatile int      done;
} xcrit_t;

#ifdef FAULT_BACKEND_PTHREAD
void osal_conf_inside_section(int round);   /* test_osal_conformance_faults.c */
#else
#define osal_conf_inside_section(round) ((void)0)
#endif

#define XCRIT_ROUNDS 20000
#define XCRIT_TASKS  4

static void xcrit_task(void *raw)
{
    xcrit_t *c = raw;
    for (int i = 0; i < XCRIT_ROUNDS; i++) {
        osal_critical_enter(&c->lock);
        if (c->inside) {
            c->violations++;
        }
        c->inside = 1;
        uint32_t v = c->shared;
        osal_conf_inside_section(i);
        for (volatile int k = 0; k < 40; k++) {
        }
        c->shared = v + 1;
        c->inside = 0;
        osal_critical_exit(&c->lock);
    }
    osal_critical_enter(&c->lock);
    c->done++;
    osal_critical_exit(&c->lock);
    osal_task_suspend(NULL);
}

OSAL_TEST(C9, portable, one_lock_contended_from_both_cores_admits_one_task_at_a_time)
{
    xcrit_t c = { .lock = OSAL_SPINLOCK_INIT };
    osal_task_t h[XCRIT_TASKS];
    for (int i = 0; i < XCRIT_TASKS; i++) {
        h[i] = spawn_small("c9x", xcrit_task, &c, (i & 1) ? FAR_CORE : NEAR_CORE);
    }
    for (int i = 0; i < 10000 && c.done < XCRIT_TASKS; i++) {
        osal_delay_ms(1);
    }
    OSAL_CHECK_INT(c.done, XCRIT_TASKS);
    OSAL_CHECK_INT(c.violations, 0);
    OSAL_CHECK_INT(c.shared, XCRIT_TASKS * XCRIT_ROUNDS);
    for (int i = 0; i < XCRIT_TASKS; i++) {
        osal_task_delete(h[i]);
    }
}

typedef struct {
    utimer_probe_t rearm, stopped, far_once, near_once;
    uint32_t       far_t0;
    osal_utimer_t  t_rearm, t_stopped, t_far, t_near;
    osal_sem_t     ready;
} xtimer_t;

static void xtimer_far_task(void *raw)
{
    xtimer_t *x = raw;
    x->far_t0 = osal_uptime_ms();
    osal_utimer_start_once(x->t_far, 30000);
    osal_utimer_start_once(x->t_rearm, 600000);
    osal_utimer_start_once(x->t_stopped, 90000);
    osal_sem_give(x->ready);
    osal_task_suspend(NULL);
}

OSAL_TEST(C8, portable, timers_started_stopped_and_rearmed_from_either_core_keep_their_rules)
{
    xtimer_t x = { .ready = osal_sem_create_binary() };
    x.t_rearm = osal_utimer_create("c8xr", utimer_cb, &x.rearm);
    x.t_stopped = osal_utimer_create("c8xs", utimer_cb, &x.stopped);
    x.t_far = osal_utimer_create("c8xf", utimer_cb, &x.far_once);
    x.t_near = osal_utimer_create("c8xn", utimer_cb, &x.near_once);
    OSAL_CHECK(x.ready && x.t_rearm && x.t_stopped && x.t_far && x.t_near);

    osal_task_t h = spawn_small("c8xt", xtimer_far_task, &x, FAR_CORE);
    OSAL_CHECK_INT(osal_sem_take(x.ready, 2000), 0);

    uint32_t t0 = osal_uptime_ms();
    OSAL_CHECK_INT(osal_utimer_start_once(x.t_rearm, 30000), 0);
    OSAL_CHECK_INT(osal_utimer_stop(x.t_stopped), 0);
    OSAL_CHECK_INT(osal_utimer_start_once(x.t_near, 30000), 0);

    osal_delay_ms(250);
    OSAL_CHECK_INT(x.far_once.fired, 1);
    OSAL_CHECK_INT(x.near_once.fired, 1);
    OSAL_CHECK_INT(x.rearm.fired, 1);
    OSAL_CHECK_INT(x.stopped.fired, 0);
    OSAL_CHECK(x.far_once.at - x.far_t0 >= 29);
    OSAL_CHECK(x.rearm.at - t0 >= 29);
    OSAL_CHECK(x.rearm.at - t0 < 500);
    OSAL_CHECK(x.near_once.at - t0 >= 29);

    osal_task_delete(h);
    osal_utimer_destroy(x.t_rearm);
    osal_utimer_destroy(x.t_stopped);
    osal_utimer_destroy(x.t_far);
    osal_utimer_destroy(x.t_near);
    osal_sem_destroy(x.ready);
}
