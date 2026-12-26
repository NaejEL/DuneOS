/*
 * conformance_qemu.c — the unchanged OSAL conformance suite over osal_dsched.c, the real scheduler core and the
 * processor's port, on QEMU (qemu_port.h names the machine). The runner is the one of the host run; this file is its target main:
 * one core brings the scheduler up, the suite runs in a task, and the process ends with the suite's status.
 */
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>

#include "osal_conformance.h"
#include "qemu_port.h"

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
    qemu_core_setup(core);
    if (core == 0u) {
        qemu_clock_init();
        qemu_libc_init();
        dsched_init(osal_dsched_hooks());
        setup();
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
