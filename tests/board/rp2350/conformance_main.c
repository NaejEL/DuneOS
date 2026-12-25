/*
 * conformance_main.c — the unchanged OSAL conformance suite over osal_dsched.c, the scheduler core and the Cortex-M33
 * port, on the two cores of the RP2350 (SPEC-SCHED-02, AC15). The bare image calls bare_main() on core 0; this file
 * starts the scheduler there, starts core 1 through the boot ROM, and runs the suite in a task. Every result line goes
 * to the log kept in RAM (USB serial and UART0 drain it). Built into the image by `dbt flash kernel --conformance`,
 * which reads platform/pico_sdk/conformance.txt. After the suite come the deliberate faults, one line each: a task
 * that overflows its stack on each core (the hook runs once, the victim never runs again, its neighbour keeps
 * running), then an overflow of the interrupt stack, which the chip must answer with a reset.
 *
 * Not run on a board by this change: the board is the owner's.
 */
#include <stdarg.h>
#include <stdint.h>

#include "arm_cpu.h"
#include "bare.h"
#include "bare_fmt.h"
#include "dsched_armv8m.h"
#include "dsched_rp2350.h"
#include "osal_conformance.h"

void dsched_rp2350_install_vectors(void (**table)(void));

extern void (*__init_array_start[])(void);
extern void (*__init_array_end[])(void);

#define RUNNER_PRIORITY 5
#define BEAT_PRIORITY 1
#define IDLE_STACK 1024u
#define INTERRUPT_STACK 4096u

static uint8_t g_idle[2][IDLE_STACK] __attribute__((aligned(8)));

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
    bare_print(line);
}

void dsched_arm_report(const char *why)
{
    bare_printf("\r\ndsched panic, core %u: %s\r\n", (unsigned)dsched_port_core_id(), why);
}

static void log_line(const char *line)
{
    bare_print(line);
    bare_print("\r\n");
}

static const char *task_name(void)
{
    const dsched_task_t *t = dsched_current();
    return t != NULL ? t->name : NULL;
}

/* The watchdog resets the chip when a registered core stops beating: one low task per core beats, and core 0's also
 * serves the USB device stack, which only runs in task context. */
static void beat_task(void *arg)
{
    unsigned core = (unsigned)(uintptr_t)arg;
    for (;;) {
        bare_core_beat(core);
        if (core == 0u) {
            bare_usb_poll();
        }
        osal_delay_ms(5);
    }
}

static volatile uint32_t g_victim_level[2];
static volatile uint32_t g_victim_done;
static volatile uint32_t g_neighbour[2];
static volatile uint32_t g_hook_calls[2];
static int g_fault_failed;

#define FAULT_CHECK(c) do { if (!(c)) { bare_printf("fault FAIL %s\r\n", #c); g_fault_failed++; } } while (0)

static bool on_overflow(osal_task_t task, const char *name)
{
    (void)task;
    if (name != NULL && name[0] == 'v') {
        g_hook_calls[name[1] - '0']++;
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
    g_victim_done += recurse(core, 1u);
    g_victim_done = 0xDEADu;
}

static void neighbour(void *arg)
{
    unsigned core = (unsigned)(uintptr_t)arg;
    for (;;) {
        g_neighbour[core]++;
        osal_delay_ms(1);
    }
}

static void task_overflow(unsigned core)
{
    static char vname[2][4] = { "v0", "v1" };
    static char nname[2][4] = { "n0", "n1" };
    osal_task_config_t nc = { .name = nname[core], .func = neighbour, .stack_size = 2048, .priority = 2,
                              .core_id = (int)core };
    nc.arg = (void *)(uintptr_t)core;
    FAULT_CHECK(osal_task_create(&nc, NULL) == 0);
    osal_task_config_t vc = { .name = vname[core], .func = victim, .stack_size = 1024, .priority = 3,
                              .core_id = (int)core };
    vc.arg = (void *)(uintptr_t)core;
    FAULT_CHECK(osal_task_create(&vc, NULL) == 0);
    for (unsigned i = 0; i < 200u && g_hook_calls[core] == 0u; i++) {
        osal_delay_ms(1);
    }
    FAULT_CHECK(g_hook_calls[core] == 1u);
    uint32_t level = g_victim_level[core];
    uint32_t alive = g_neighbour[core];
    osal_delay_ms(100);
    FAULT_CHECK(g_hook_calls[core] == 1u);
    FAULT_CHECK(g_victim_level[core] == level);
    FAULT_CHECK(g_victim_done == 0u);
    FAULT_CHECK(g_neighbour[core] > alive + 20u);
    bare_printf("fault task stack overflow, core %u: hook %u, victim stopped at level %u, neighbour kept running\r\n",
                core, (unsigned)g_hook_calls[core], (unsigned)level);
}

/* Device interrupt 0 of core 0, never used by the image, runs at the port's priority and recurses until the
 * interrupt stack's limit stops it. The fault's own entry then has no room either, which the architecture
 * answers with a lockup (B3.31): the watchdog must reset the chip, and the next boot prints the hang report. */
__attribute__((noinline)) static uint32_t irq_recurse(uint32_t n)
{
    volatile uint8_t pad[64];
    pad[0] = (uint8_t)n;
    uint32_t r = n < 0xFFFFFFF0u ? irq_recurse(n + 1u) : 0u;
    return r + pad[0];
}

static void irq_overflow_handler(void)
{
    (void)irq_recurse(0u);
}

static void interrupt_overflow(void *arg)
{
    (void)arg;
    __vectors_core0[16] = irq_overflow_handler;
    DSCHED_ARM_SCS8(DSCHED_ARM_NVIC_IPR) = (uint8_t)DSCHED_ARM_PRIO_IRQ;
    DSCHED_ARM_SCS(DSCHED_ARM_NVIC_ISER) = 1u;
    bare_print("fault interrupt stack overflow, core 0: the chip must reset now\r\n");
    DSCHED_ARM_SCS(DSCHED_ARM_NVIC_ISPR) = 1u;
    for (;;) {
        osal_delay_ms(1000);
    }
}

static void runner_task(void *arg)
{
    (void)arg;
    osal_conf_line_sink = log_line;
    int rc = osal_conf_run("test_osal_conformance_dsched_2", false);
    bare_printf("conformance %s\r\n", rc == 0 ? "PASSED" : "FAILED");
    osal_set_stack_overflow_handler(on_overflow);
    task_overflow(0u);
    task_overflow(1u);
    bare_printf("faults of tasks %s\r\n", g_fault_failed == 0 ? "PASSED" : "FAILED");
    osal_task_config_t ic = { .name = "irqoverflow", .func = interrupt_overflow, .stack_size = 1024, .priority = 4,
                              .core_id = 0 };
    (void)osal_task_create(&ic, NULL);
    for (;;) {
        osal_delay_ms(1000);
    }
}

static void make_tasks(void)
{
    if (osal_dsched_start() != 0) {
        bare_print("cannot start the timer service\r\n");
        for (;;) {
        }
    }
    for (unsigned core = 0; core < 2u; core++) {
        osal_task_config_t cfg = { .name = core == 0u ? "beat0" : "beat1", .func = beat_task,
                                   .stack_size = 2048, .priority = BEAT_PRIORITY, .core_id = (int)core };
        cfg.arg = (void *)(uintptr_t)core;
        (void)osal_task_create(&cfg, NULL);
    }
    osal_task_config_t run = { .name = "runner", .func = runner_task, .stack_size = OSAL_CONF_STACK,
                               .priority = RUNNER_PRIORITY, .core_id = OSAL_CORE_ANY };
    (void)osal_task_create(&run, NULL);
}

static void core_setup(unsigned core, arm_isr_t *vectors, uint32_t stack_top)
{
    arm_core_init(vectors);
    dsched_arm_core_init(core, stack_top - INTERRUPT_STACK + 32u);
    dsched_rp2350_core_irqs();
}

static void core1_main(void)
{
    core_setup(1u, __vectors_core1, (uint32_t)(uintptr_t)&__stack_top_core1);
    arm_cpsie();
    dsched_start(g_idle[1], IDLE_STACK);
    for (;;) {
    }
}

void bare_main(void)
{
    arm_cpsid();
    for (void (**f)(void) = __init_array_start; f < __init_array_end; f++) {
        (*f)();
    }
    dsched_rp2350_install_vectors((void (**)(void))__vectors_core0);
    for (unsigned i = 0; i < ARM_VECTOR_COUNT; i++) {
        __vectors_core1[i] = __vectors_core0[i];
    }
    __vectors_core1[0] = (arm_isr_t)&__stack_top_core1;
    core_setup(0u, __vectors_core0, (uint32_t)(uintptr_t)&__stack_top_core0);
    dsched_rp2350_clock_init();
    bare_set_task_name_hook(task_name);
    dsched_init(osal_dsched_hooks());
    make_tasks();
    bare_core_register(1u);
    if (dsched_rp2350_start_core1((uint32_t)(uintptr_t)__vectors_core1, (uint32_t)(uintptr_t)&__stack_top_core1,
                                  (uint32_t)(uintptr_t)core1_main | 1u) != 0) {
        bare_print("core 1 did not answer the boot ROM\r\n");
    }
    dsched_start(g_idle[0], IDLE_STACK);
    for (;;) {
    }
}
