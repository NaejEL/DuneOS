/*
 * test_dsched_posix — AC11: the PC port (lib/sched/port/posix) under the real core, one host thread per core.
 *   preempt   a task that never calls the OS is preempted by a timer.
 *   ipi       a directed interrupt reaches a core that spins (2 and 4 cores).
 *   lock      1,000,000 increments made under the scheduler lock from every core lose none.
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
#define INCREMENTS    1000000u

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
    for (unsigned i = 0; i < 2000 && atomic_load(&g_done) < NC; i++) {
        wait_ms(5);
    }
    CHECK(atomic_load(&g_done) == NC);
    CHECK(g_counter == (uint64_t)each * NC);
}

/* --- driver ------------------------------------------------------------------------------------- */

static void coordinator(void *arg)
{
    (void)arg;
    phase_preempt();
#if NC > 1
    phase_ipi();
#endif
    phase_lock();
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
    alarm(120);
    dsched_posix_run(NULL, setup, NULL);
}
