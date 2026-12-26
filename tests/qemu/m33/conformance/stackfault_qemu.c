/*
 * stackfault_qemu.c — a task overflows its stack on a core of a QEMU machine and the port's stack limit stops it
 * (SPEC-SCHED-02 B2; the contract the port keeps for the core: a task whose frame was not saved is never resumed).
 *
 * One image, two victims per core, one after the other: one recurses, one leaps over the end. For each: the stack-overflow hook of the backend runs
 * once for that task, and the victim never runs again (a counter it advances at every level stops). The other
 * task and the other core keep running (their own counters keep advancing). Then the same fault inside a masked
 * section must end in a panic, not in a resumed task: asserted by the port, run by hand (see run_qemu.py).
 */
#include <stdio.h>

#include "osal_conformance.h"
#include "qemu_port.h"

void osal_dsched_panic_print(const char *fmt, ...)
{
    sh_puts(fmt);
}

static volatile uint32_t g_victim_level[DSCHED_NUM_CORES];
static volatile uint32_t g_neighbour[DSCHED_NUM_CORES];
static volatile uint32_t g_hook_calls[DSCHED_NUM_CORES];
static volatile int g_hook_core = -1;
static volatile uint32_t g_victim_returned;
static int g_failed;

#define CHECK(c) do { if (!(c)) { sh_puts("FAIL " #c "\n"); g_failed++; } } while (0)

static bool on_overflow(osal_task_t task, const char *name)
{
    (void)task;
    if (name != NULL && (name[0] == 'v' || name[0] == 'w')) {
        unsigned c = (unsigned)(name[1] - '0');
        g_hook_calls[c]++;
        g_hook_core = (int)c;
    }
    return true;
}

__attribute__((noinline)) static uint32_t recurse(unsigned core, uint32_t n)
{
    volatile uint8_t pad[48];
    pad[0] = (uint8_t)n;
    g_victim_level[core] = n;
    uint32_t r = n < 0xFFFFFFF0u ? recurse(core, n + 1u) : 0u;
    return r + pad[0];
}

static void victim(void *arg)
{
    unsigned core = (unsigned)(uintptr_t)arg;
    g_victim_level[core] = 1u;
    g_victim_returned += recurse(core, 1u);
    g_victim_returned = 0xDEADu;
}

/* Moves the stack pointer far below the stack in one step and touches nothing on the way: a zone under the stack never
 * sees it. */
__attribute__((noinline)) static void leap(unsigned core)
{
    volatile uint8_t big[900];
    __asm__ volatile("" : : "r"(big));
    for (;;) {
        g_victim_level[core]++;
    }
}

static void leaper(void *arg)
{
    /* There is no tick: a port without a hardware limit finds the leap at the next interrupt, and this is it. */
    dsched_port_timer_arm(dsched_port_now_us() + 2000u);
    leap((unsigned)(uintptr_t)arg);
}

static void neighbour(void *arg)
{
    unsigned core = (unsigned)(uintptr_t)arg;
    for (;;) {
        g_neighbour[core]++;
        osal_delay_ms(1);
    }
}

static void run_one(unsigned core, void (*func)(void *))
{
    static char names[2][2][4] = { { "v0", "v1" }, { "w0", "w1" } };
    unsigned kind = func == leaper;
    static char nnames[2][4] = { "n0", "n1" };
    osal_task_config_t nc = { .name = nnames[core], .func = neighbour, .stack_size = 2048, .priority = 2,
                              .core_id = (int)core };
    nc.arg = (void *)(uintptr_t)core;
    if (kind == 0u) {
        CHECK(osal_task_create(&nc, NULL) == 0);
    }
    g_hook_calls[core] = 0u;
    osal_task_config_t vc = { .name = names[kind][core], .func = func, .stack_size = 1024, .priority = 3,
                              .core_id = (int)core };
    vc.arg = (void *)(uintptr_t)core;
    CHECK(osal_task_create(&vc, NULL) == 0);

    for (unsigned i = 0; i < 200u && g_hook_calls[core] == 0u; i++) {
        osal_delay_ms(1);
    }
    { char b[80]; snprintf(b, sizeof b, "core %u: hook calls %u level %u neighbour %u\n", core, (unsigned)g_hook_calls[core], (unsigned)g_victim_level[core], (unsigned)g_neighbour[core]); sh_puts(b); }
    CHECK(g_hook_calls[core] == 1u);
    uint32_t level = g_victim_level[core];
    uint32_t alive = g_neighbour[core];
    osal_delay_ms(100);
    CHECK(g_hook_calls[core] == 1u);
    CHECK(g_victim_level[core] == level);
    CHECK(g_victim_returned == 0u);
    CHECK(g_neighbour[core] > alive + 20u);
}

static void runner(void *arg)
{
    (void)arg;
    osal_set_stack_overflow_handler(on_overflow);
    for (unsigned core = 0; core < DSCHED_NUM_CORES; core++) {
        run_one(core, victim);
        run_one(core, leaper);
    }
    qemu_stack_report();
    char b[64];
    snprintf(b, sizeof b, "stackfault: %d failed\n", g_failed);
    sh_puts(b);
    sh_exit(g_failed != 0);
}

#define IDLE_STACK 1024u
static uint8_t g_idle[DSCHED_NUM_CORES][IDLE_STACK] __attribute__((aligned(8)));

void qemu_main(unsigned core)
{
    qemu_core_setup(core);
    if (core == 0u) {
        qemu_clock_init();
        qemu_libc_init();
        dsched_init(osal_dsched_hooks());
        (void)osal_dsched_start();
        osal_task_config_t cfg = { .name = "runner", .func = runner, .stack_size = 4096, .priority = 5,
                                   .core_id = OSAL_CORE_ANY };
        (void)osal_task_create(&cfg, NULL);
#if DSCHED_NUM_CORES > 1
        qemu_start_core1();
#endif
        (void)dsched_port_irq_off();
    } else {
        qemu_irqs_on();
    }
    dsched_start(g_idle[core], IDLE_STACK);
    for (;;) {
    }
}
