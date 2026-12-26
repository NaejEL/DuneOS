/*
 * conformance_qemu.c — the unchanged OSAL conformance suite over osal_dsched.c, the real scheduler core and the Arm
 * port, on QEMU's AN521 (SPEC-SCHED-02 AC14). The runner is the one of the host run; this file is its target main:
 * one core brings the scheduler up, the suite runs in a task, and the process ends with the suite's status.
 */
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>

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
    vsnprintf(line, sizeof line, fmt, ap);
    va_end(ap);
    sh_puts(line);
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

#define RUNNER_PRIORITY 5
#define IDLE_STACK 1024u
static uint8_t g_idle[DSCHED_NUM_CORES][IDLE_STACK] __attribute__((aligned(8)));

static void runner_task(void *arg)
{
    (void)arg;
    char title[64];
    snprintf(title, sizeof title, "test_osal_conformance_dsched_%d", OSAL_NUM_CORES);
    int rc = osal_conf_run(title, false);
    fflush(stdout);
    qemu_stack_report();
    sh_exit(rc);
}

static void setup(void)
{
    if (osal_dsched_start() != 0) {
        sh_puts("cannot start the timer service\n");
        sh_exit(2);
    }
    osal_task_config_t cfg = {
        .name = "runner", .func = runner_task, .stack_size = OSAL_CONF_STACK,
        .priority = RUNNER_PRIORITY, .core_id = OSAL_CORE_ANY,
    };
    if (osal_task_create(&cfg, NULL) != 0) {
        sh_puts("cannot create the runner task\n");
        sh_exit(2);
    }
}

void qemu_main(unsigned core)
{
    uint32_t bottom = core == 0u ? (uint32_t)(uintptr_t)&__stack_bottom_core0 : (uint32_t)(uintptr_t)&__stack_bottom_core1;
    dsched_arm_core_init(core, bottom + 32u);
    qemu_core_irqs();
    if (core == 0u) {
        qemu_clock_init();
        qemu_libc_init();
        dsched_init(osal_dsched_hooks());
        setup();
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
