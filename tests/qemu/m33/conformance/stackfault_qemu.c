/*
 * stackfault_qemu.c — a task overflows its stack on a core of QEMU's AN521 and the port's PSPLIM check stops it
 * (SPEC-SCHED-02 B2; the contract the port keeps for the core: a task whose frame was not saved is never resumed).
 *
 * One image, two victims, one per core, one after the other. For each: the stack-overflow hook of the backend runs
 * once for that task, and the victim never runs again (a counter it advances at every level stops). The other
 * task and the other core keep running (their own counters keep advancing). Then the same fault inside a masked
 * section must end in a panic, not in a resumed task: asserted by the port, run by hand (see run_qemu.py).
 */
#include <stdio.h>

#include "dsched_armv8m.h"
#include "osal_conformance.h"
#include "semihost.h"

extern uint32_t __stack_bottom_core0, __stack_bottom_core1;
const void *qemu_vectors1(void);
void qemu_clock_init(void);
void qemu_core_irqs(void);
void qemu_release_core1(const void *vectors1);
void qemu_libc_init(void);
void qemu_stack_report(void);

void osal_dsched_panic_print(const char *fmt, ...)
{
    sh_puts(fmt);
}

void fault_c(uint32_t exc_return, const uint32_t *frame, uint32_t ipsr)
{
    if (dsched_arm_stack_fault(exc_return)) {
        return;
    }
    char b[120];
    snprintf(b, sizeof b, "FAULT ipsr=%u exc_return=%08x cfsr=%08x pc=%08x lr=%08x\n", (unsigned)ipsr,
             (unsigned)exc_return, (unsigned)DSCHED_ARM_SCS(DSCHED_ARM_CFSR), (unsigned)frame[6], (unsigned)frame[5]);
    sh_puts(b);
    sh_exit(2);
}

void Unexpected_Handler(void)
{
    sh_puts("FAULT: an unexpected interrupt\n");
    sh_exit(2);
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
    if (name != NULL && name[0] == 'v') {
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

static void neighbour(void *arg)
{
    unsigned core = (unsigned)(uintptr_t)arg;
    for (;;) {
        g_neighbour[core]++;
        osal_delay_ms(1);
    }
}

static void run_one(unsigned core)
{
    static char names[2][4] = { "v0", "v1" };
    static char nnames[2][4] = { "n0", "n1" };
    osal_task_config_t nc = { .name = nnames[core], .func = neighbour, .stack_size = 2048, .priority = 2,
                              .core_id = (int)core };
    nc.arg = (void *)(uintptr_t)core;
    CHECK(osal_task_create(&nc, NULL) == 0);
    osal_task_config_t vc = { .name = names[core], .func = victim, .stack_size = 1024, .priority = 3,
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
    run_one(0u);
#if DSCHED_NUM_CORES > 1
    run_one(1u);
#endif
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
    uint32_t bottom = core == 0u ? (uint32_t)(uintptr_t)&__stack_bottom_core0 : (uint32_t)(uintptr_t)&__stack_bottom_core1;
    dsched_arm_core_init(core, bottom + 32u);
    qemu_core_irqs();
    if (core == 0u) {
        qemu_clock_init();
        qemu_libc_init();
        dsched_init(osal_dsched_hooks());
        (void)osal_dsched_start();
        osal_task_config_t cfg = { .name = "runner", .func = runner, .stack_size = 4096, .priority = 5,
                                   .core_id = OSAL_CORE_ANY };
        (void)osal_task_create(&cfg, NULL);
#if DSCHED_NUM_CORES > 1
        qemu_release_core1(qemu_vectors1());
#endif
        (void)dsched_port_irq_off();
    } else {
        __asm__ volatile("cpsie i");
    }
    dsched_start(g_idle[core], IDLE_STACK);
    for (;;) {
    }
}
