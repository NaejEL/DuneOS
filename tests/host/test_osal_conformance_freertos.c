/*
 * test_osal_conformance_freertos.c — runs the OSAL conformance suite on the standard
 * FreeRTOS backend (osal_freertos.c) over upstream FreeRTOS-Kernel's GCC/Posix port,
 * one core, scheduler tests included: a real priority scheduler on the host. The suite
 * runs in a task of the RTOS, which ends the process with the suite's status.
 */
#include <stdio.h>
#include <stdlib.h>

#include "FreeRTOS.h"
#include "task.h"

#include "osal_conformance.h"

_Static_assert(OSAL_NUM_CORES == 1, "the Posix port is the single-core path");

unsigned osal_freertos_task_sem_released(void);
bool osal_freertos_stack_overflow_dispatch(osal_task_t task, const char *name);

unsigned osal_conf_task_sem_released(void)
{
    return osal_freertos_task_sem_released();
}

bool osal_conf_overflow_dispatch(osal_task_t task, const char *name)
{
    return osal_freertos_stack_overflow_dispatch(task, name);
}

bool osal_conf_mutex_inherits(void)
{
    return true;
}

/* Above every helper task of the suite (priority 1 to 3) and above the timer service
 * task, so the suite's own waits are the only thing that lets a helper run. */
#define RUNNER_PRIORITY 5

static void runner_task(void *arg)
{
    (void)arg;
    int rc = osal_conf_run("test_osal_conformance_freertos", false);
    fflush(stdout);
    exit(rc);
}

int main(void)
{
    if (xTaskCreate(runner_task, "runner", configMINIMAL_STACK_SIZE, NULL, RUNNER_PRIORITY,
                    NULL) != pdPASS) {
        fprintf(stderr, "cannot create the runner task\n");
        return 2;
    }
    vTaskStartScheduler();
    return 2;
}
