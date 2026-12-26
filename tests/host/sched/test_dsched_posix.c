/*
 * test_dsched_posix — AC11: the PC port (lib/sched/port/posix) under the real core, one host thread per core.
 *   preempt   a task that never calls the OS is preempted by a timer.
 *   ipi       a directed interrupt reaches a core that spins (2 and 4 cores).
 *   lock      1,000,000 increments made under the scheduler lock from every core lose none.
 *   fair      cores that take the lock again at once are served in the order they asked: none is bypassed by more
 *             than a few acquisitions (dsched_port.h requires a fair lock).
 * One coordinator task runs the three and ends the process. Only it reports.
 */
#include <stdatomic.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include "dsched_posix.h"
#include "dsched_internal.h"

#define NC            DSCHED_NUM_CORES
#define STACK_BYTES   8192u
#define INCREMENTS    100000u
#define ALARM_S       120u

static uint8_t       g_stack[8 + NC][STACK_BYTES] __attribute__((aligned(16)));
static dsched_task_t g_task[8 + NC];
static int           g_fails;

#define CHECK(c) do { if (!(c)) { g_fails++; fprintf(stderr, "  FAIL %s:%d  %s\n", __FILE__, __LINE__, #c); } } while (0)

static dsched_task_t *spawn(unsigned i, const char *name, void (*fn)(void *), void *arg, uint8_t level, int core)
{
    dsched_task_cfg_t cfg;
    memset(&cfg, 0, sizeof cfg);
    cfg.name = name;
    cfg.entry = fn;
    cfg.arg = arg;
    cfg.stack = g_stack[i];
    cfg.stack_size = STACK_BYTES;
    cfg.level = level;
    cfg.policy = DSCHED_FIFO;
    cfg.core = core;
    int r = dsched_task_init(&g_task[i], &cfg);
    CHECK(r == 0);
    return &g_task[i];
}

static void wait_ms(unsigned ms)
{
    dsched_sleep_us((uint64_t)ms * 1000u);
}

/* --- preempt ------------------------------------------------------------------------------------ */

static volatile uint64_t   g_spin;
static volatile unsigned   g_wakes;
static volatile uint64_t   g_spin_at_wake[8];
static volatile uint64_t   g_lateness_us[8];

static void spinner(void *arg)
{
    (void)arg;
    for (;;) {
        g_spin++;
    }
}

static void sleeper(void *arg)
{
    (void)arg;
    for (unsigned i = 0; i < 5; i++) {
        uint64_t due = dsched_now_us() + 20000u;
        dsched_sleep_until_us(due);
        g_spin_at_wake[i] = g_spin;
        g_lateness_us[i] = dsched_now_us() - due;
        g_wakes = i + 1;
    }
    dsched_task_suspend(NULL);
}

static void phase_preempt(void)
{
    dsched_task_t *sp = spawn(1, "spin", spinner, NULL, 10, 0);
    dsched_task_t *sl = spawn(2, "sleep", sleeper, NULL, 20, 0);
    wait_ms(300);
    CHECK(g_wakes == 5);
    for (unsigned i = 0; i < g_wakes; i++) {
        CHECK(g_lateness_us[i] < 200000u);
        CHECK(i == 0 || g_spin_at_wake[i] > g_spin_at_wake[i - 1]);
    }
    CHECK(g_spin > 0);
    CHECK(dsched_task_delete(sl) == 0);
    CHECK(dsched_task_delete(sp) == 0);
}

/* --- ipi ---------------------------------------------------------------------------------------- */

#if NC > 1
static volatile int      g_ran;
static volatile int      g_target_core = -1;
static volatile uint64_t g_spin2;

static void spinner2(void *arg)
{
    (void)arg;
    for (;;) {
        g_spin2++;
    }
}

static void waker(void *arg)
{
    (void)arg;
    dsched_task_suspend(NULL);
    g_target_core = dsched_posix_core();
    g_ran = 1;
    dsched_task_suspend(NULL);
}

static void phase_ipi(void)
{
    int core = NC - 1;
    dsched_task_t *sp = spawn(3, "spin2", spinner2, NULL, 10, core);
    dsched_task_t *wk = spawn(4, "waker", waker, NULL, 30, core);
    wait_ms(50);
    CHECK(g_spin2 > 0);
    uint32_t before = dsched_stats().ipis;
    dsched_task_resume(wk);
    for (unsigned i = 0; i < 100 && !g_ran; i++) {
        wait_ms(5);
    }
    CHECK(g_ran == 1);
    CHECK(g_target_core == core);
    CHECK(dsched_stats().ipis > before);
    CHECK(dsched_task_delete(wk) == 0);
    CHECK(dsched_task_delete(sp) == 0);
}
#endif

/* --- lock --------------------------------------------------------------------------------------- */

static volatile uint64_t g_counter;
static _Atomic unsigned  g_done;

static void incrementer(void *arg)
{
    unsigned n = (unsigned)(uintptr_t)arg;
    for (unsigned i = 0; i < n; i++) {
        dsched_irq_t s = dsched_lock();
        g_counter = g_counter + 1;
        dsched_unlock(s);
    }
    atomic_fetch_add(&g_done, 1);
    dsched_task_suspend(NULL);
}

static void phase_lock(void)
{
    unsigned each = INCREMENTS / NC;
    for (unsigned c = 0; c < NC; c++) {
        spawn(5 + c, "inc", incrementer, (void *)(uintptr_t)each, 10, (int)c);
    }
    /* The bound is progress, not the clock: a loaded PC slows the ticket lock, and only a counter that stops moving
     * for 10 s is a hang. */
    uint64_t seen = 0;
    unsigned still = 0;
    while (atomic_load(&g_done) < NC && still < 2000) {
        wait_ms(5);
        uint64_t now = g_counter;
        still = now == seen ? still + 1u : 0u;
        if (still == 0u) {
            alarm(ALARM_S);
        }
        seen = now;
    }
    CHECK(atomic_load(&g_done) == NC);
    CHECK(g_counter == (uint64_t)each * NC);
}

#if NC > 1
/* --- fair --------------------------------------------------------------------------------------- */

#define FAIR_TRIALS 400u

static _Atomic unsigned g_trial, g_b_armed, g_b_ready, g_b_done;
static uint64_t g_seq, g_b_seq;

/* Core 1 asks for the lock while core 0 holds it, and core 0 takes it again the moment it has let it go: a fair
 * lock serves the core that has been waiting for 100 us first, every time. */
static void fair_waiter(void *arg)
{
    (void)arg;
    /* Masked from before the first trial to after the last: a handler of this core, or its first switch to this
     * task, would wait for the lock that the holder keeps until this core has asked for it. */
    dsched_irq_t s = dsched_port_irq_off();
    atomic_store_explicit(&g_b_armed, 1u, memory_order_release);
    for (unsigned t = 1; t <= FAIR_TRIALS; t++) {
        while (atomic_load_explicit(&g_trial, memory_order_acquire) != t) {
        }
        atomic_store_explicit(&g_b_ready, t, memory_order_release);
        dsched_port_lock();
        g_b_seq = ++g_seq;
        dsched_port_unlock();
        atomic_store_explicit(&g_b_done, t, memory_order_release);
    }
    dsched_port_irq_restore(s);
    atomic_fetch_add(&g_done, 1);
    dsched_task_suspend(NULL);
}

static unsigned g_unfair;

static void fair_holder(void *arg)
{
    (void)arg;
    while (atomic_load_explicit(&g_b_armed, memory_order_acquire) == 0u) {
    }
    for (unsigned t = 1; t <= FAIR_TRIALS; t++) {
        dsched_irq_t s = dsched_lock();
        atomic_store_explicit(&g_trial, t, memory_order_release);
        while (atomic_load_explicit(&g_b_ready, memory_order_acquire) != t) {
        }
        uint64_t until = dsched_port_now_us() + 100u;
        while (dsched_port_now_us() < until) {
        }
        g_seq++;
        dsched_unlock(s);
        s = dsched_lock();
        uint64_t again = ++g_seq;
        dsched_unlock(s);
        while (atomic_load_explicit(&g_b_done, memory_order_acquire) != t) {
        }
        if (again < g_b_seq) {
            g_unfair++;
        }
    }
    atomic_fetch_add(&g_done, 1);
    dsched_task_suspend(NULL);
}

static void phase_fair(void)
{
    atomic_store(&g_done, 0);
    spawn(8, "fair-b", fair_waiter, NULL, 10, 1);
    spawn(9, "fair-a", fair_holder, NULL, 10, 0);
    for (unsigned i = 0; i < 4000 && atomic_load(&g_done) < 2; i++) {
        wait_ms(5);
    }
    CHECK(atomic_load(&g_done) == 2);
    if (g_unfair != 0u) {
        fprintf(stderr, "  the core that had waited 100 us was served second in %u of %u trials\n", g_unfair, FAIR_TRIALS);
    }
    CHECK(g_unfair == 0u);
}
#endif

/* --- driver ------------------------------------------------------------------------------------- */

static void coordinator(void *arg)
{
    (void)arg;
    phase_preempt();
#if NC > 1
    phase_ipi();
#endif
    phase_lock();
#if NC > 1
    phase_fair();
#endif
    fprintf(g_fails ? stderr : stdout, "test_dsched_posix_%d: %d failed\n", NC, g_fails);
    dsched_posix_exit(g_fails != 0);
}

static void setup(void *arg)
{
    (void)arg;
    spawn(0, "coord", coordinator, NULL, 30, 0);
}

int main(void)
{
    alarm(ALARM_S);
    dsched_posix_run(NULL, setup, NULL);
}
