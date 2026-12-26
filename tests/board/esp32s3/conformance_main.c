/*
 * conformance_main.c — the unchanged OSAL conformance suite over osal_dsched.c, the scheduler core and the Xtensa port, on
 * the two cores of the ESP32-S3. Then the deliberate faults: on each core, a task that recurses into the end of its
 * stack, and one that leaps over the watched zone. The hook runs once for each, the victim never runs again, its
 * neighbour keeps running.
 */
#include <stdarg.h>
#include <stdint.h>

#include "bare_fmt.h"
#include "image.h"
#include "osal_conformance.h"
#include "duneos/dsched.h"

#define RUNNER_PRIORITY 5
#define IDLE_STACK 1024u
/* Turns of the neighbour in 100 ms. A loaded PC may give the emulator only a few. */
#ifdef IMAGE_ON_QEMU
#define NEIGHBOUR_MIN 0u
#else
#define NEIGHBOUR_MIN 20u
#endif

const char image_name[] = "clauses";

static uint8_t g_idle[2][IDLE_STACK] __attribute__((aligned(16)));

unsigned osal_conf_task_sem_released(void)
{
    return osal_dsched_task_sem_released();
}

bool osal_conf_overflow_dispatch(osal_task_t task, const char *name)
{
    return osal_dsched_stack_overflow_dispatch(task, name);
}

bool osal_conf_mutex_inherits(void)
{
    return true;
}

void osal_dsched_panic_print(const char *fmt, ...)
{
    char line[160];
    va_list ap;
    va_start(ap, fmt);
    bare_vformat(line, sizeof line, fmt, ap);
    va_end(ap);
    image_print(line);
}

static void test_started(const char *clause, const char *name)
{
    (void)clause;
    image_doing(name);
}

/* The watchdog is fed while both cores run this. */
static void beat_task(void *arg)
{
    unsigned core = (unsigned)(uintptr_t)arg;
    for (;;) {
        image_beat(core);
        if (core == 0u) {
            image_poll();
        }
        osal_delay_ms(5);
    }
}

static volatile uint32_t g_level[2];
static volatile uint32_t g_returned;
static volatile uint32_t g_neighbour[2];
static volatile uint32_t g_hooks[2];
static int g_failed;

#define FAULT_CHECK(c) do { if (!(c)) { image_printf("fault FAIL %s\r\n", #c); g_failed++; } } while (0)

static bool on_overflow(osal_task_t task, const char *name)
{
    (void)task;
    if (name != NULL && name[0] == 'v') {
        g_hooks[name[1] - '0']++;
    }
    return true;
}

__attribute__((noinline)) static uint32_t recurse(unsigned core, uint32_t n)
{
    volatile uint8_t pad[16];
    pad[0] = (uint8_t)n;
    g_level[core]++;
    return (n != UINT32_MAX ? recurse(core, n + 1u) : 0u) + pad[0];
}

static void recurser(void *arg)
{
    g_returned += 1u + recurse((unsigned)(uintptr_t)arg, 1u);
}

/* Moves the stack pointer under the stack in one step and writes nothing on the way: the next interrupt finds it. */
static void leaper(void *arg)
{
    unsigned core = (unsigned)(uintptr_t)arg;
    dsched_port_timer_arm(dsched_port_now_us() + 2000u);
    __asm__ volatile("addi a2, a1, -1024\n\tmovsp a1, a2" : : : "a2", "memory");
    for (;;) {
        g_level[core]++;
    }
}

static void neighbour(void *arg)
{
    for (;;) {
        g_neighbour[(uintptr_t)arg]++;
        osal_delay_ms(1);
    }
}

static void overflow(unsigned core, const char *how, void (*fn)(void *))
{
    static const char *const names[2] = { "v0", "v1" };
    image_doing(how);
    osal_task_config_t cfg = { .name = names[core], .func = fn, .stack_size = 1024, .priority = 3, .core_id = (int)core,
                               .arg = (void *)(uintptr_t)core };
    g_hooks[core] = 0u;
    g_level[core] = 0u;
    FAULT_CHECK(osal_task_create(&cfg, NULL) == 0);
    for (unsigned i = 0; i < 400u && g_hooks[core] == 0u; i++) {
        osal_delay_ms(1);
    }
    uint32_t level = g_level[core], alive = g_neighbour[core];
    osal_delay_ms(100);
    FAULT_CHECK(g_hooks[core] == 1u);
    FAULT_CHECK(g_level[core] == level);
    FAULT_CHECK(g_returned == 0u);
    /* The watchpoint stops the recursion at the end of the stack, before any interrupt could. */
    FAULT_CHECK(fn != recurser || level <= 1024u / 32u);
    FAULT_CHECK(g_neighbour[core] > alive + NEIGHBOUR_MIN);
    image_printf("fault %s, core %u: hook %u, victim stopped at %u, neighbour kept running\r\n", how, core,
                 (unsigned)g_hooks[core], (unsigned)level);
}

static void returns(void *arg)
{
    *(volatile uint32_t *)arg = 1u;
}

/* A task whose entry returns ends as if it had called dsched_task_exit(): the OSAL's own tasks never do it. */
static void task_that_returns(void)
{
    static osal_static_tcb_t tcb;
    static uint8_t stack[1024] __attribute__((aligned(16)));
    static volatile uint32_t ran;
    image_doing("a task returns");
    dsched_task_t *t = (dsched_task_t *)&tcb;
    dsched_task_cfg_t cfg = { .name = "ret", .entry = returns, .arg = (void *)&ran, .stack = stack, .stack_size = sizeof stack,
                              .level = 1, .policy = DSCHED_ORDINARY, .core = 1 };
    FAULT_CHECK(dsched_task_init(t, &cfg) == 0);
    for (unsigned i = 0; i < 400u && *(volatile uint8_t *)&t->state != DSCHED_ST_FREE; i++) {
        osal_delay_ms(1);
    }
    FAULT_CHECK(ran == 1u && *(volatile uint8_t *)&t->state == DSCHED_ST_FREE);
}

static void runner_task(void *arg)
{
    (void)arg;
    osal_conf_start_sink = test_started;
#ifndef IMAGE_FAULTS_ONLY
    int rc = osal_conf_run("test_osal_conformance_dsched_2", false);
    image_printf("conformance %s\r\n", rc == 0 ? "PASSED" : "FAILED");
#endif
    osal_set_stack_overflow_handler(on_overflow);
    static const char *const names[2] = { "n0", "n1" };
    for (unsigned core = 0; core < 2u; core++) {
        osal_task_config_t cfg = { .name = names[core], .func = neighbour, .stack_size = 2048, .priority = 2,
                                   .core_id = (int)core, .arg = (void *)(uintptr_t)core };
        FAULT_CHECK(osal_task_create(&cfg, NULL) == 0);
    }
    for (unsigned core = 0; core < 2u; core++) {
        overflow(core, "stack recursion", recurser);
        overflow(core, "stack leap", leaper);
    }
    task_that_returns();
    image_printf("faults of tasks %s\r\n", g_failed == 0 ? "PASSED" : "FAILED");
    image_finished();
    for (;;) {
        osal_delay_ms(1000);
    }
}

static void make_task(const char *name, void (*fn)(void *), unsigned arg, uint32_t stack, int priority, int core)
{
    osal_task_config_t cfg = { .name = name, .func = fn, .stack_size = stack, .priority = (uint8_t)priority,
                               .core_id = core, .arg = (void *)(uintptr_t)arg };
    if (osal_task_create(&cfg, NULL) != 0) {
        dsched_port_panic("cannot create a task of the image");
    }
}

void image_core1_main(void)
{
    __asm__ volatile("rsil a2, 0" : : : "a2");
    dsched_start(g_idle[1], IDLE_STACK);
    for (;;) {
    }
}

void image_main(void)
{
    dsched_init(osal_dsched_hooks());
    if (osal_dsched_start() != 0) {
        dsched_port_panic("cannot start the timer service");
    }
    make_task("beat0", beat_task, 0u, 3072u, osal_max_priority(), 0);
    make_task("beat1", beat_task, 1u, 2048u, osal_max_priority(), 1);
    make_task("runner", runner_task, 0u, OSAL_CONF_STACK, RUNNER_PRIORITY, OSAL_CORE_ANY);
    image_start_core1();
    dsched_start(g_idle[0], IDLE_STACK);
    for (;;) {
    }
}
