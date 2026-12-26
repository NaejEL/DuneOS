/* What the FreeRTOS adapter takes from its chip, on the PC port, and the start of the scheduler for the tests. */
#include <stdio.h>
#include <stdlib.h>

#include "dsched_posix.h"
#include "rtos_internal.h"

void rtos_task_end(osal_task_t t);

void *pvPortMalloc(size_t n) { return malloc(n); }
void  vPortFree(void *p)     { free(p); }

bool rtos_isr_level_ok(void)
{
    return true;
}

void rtos_ready(void)
{
}

static void (*s_make_tasks)(void);

static void first_tasks(void *arg)
{
    (void)arg;
    osal_set_task_end_hook(rtos_task_end);
    if (osal_dsched_start() != 0) {
        abort();
    }
    s_make_tasks();
}

void rtos_host_run(void (*make_tasks)(void))
{
    s_make_tasks = make_tasks;
    dsched_posix_run(osal_dsched_hooks(), first_tasks, NULL);
}

/* The port half of the API, one core: a critical section is the interrupt mask, and nests. */
static unsigned s_depth;
static dsched_irq_t s_level;

void vPortEnterCritical(void)
{
    dsched_irq_t s = dsched_port_irq_off();
    if (s_depth++ == 0u) {
        s_level = s;
    }
}

void vPortExitCritical(void)
{
    if (--s_depth == 0u) {
        dsched_port_irq_restore(s_level);
    }
}

UBaseType_t xPortSetInterruptMask(void)
{
    return (UBaseType_t)dsched_port_irq_off();
}

void vPortClearInterruptMask(UBaseType_t level)
{
    dsched_port_irq_restore((dsched_irq_t)level);
}

void vPortYield(void)
{
    dsched_yield();
}
