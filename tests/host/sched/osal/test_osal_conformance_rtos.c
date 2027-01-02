/*
 * test_osal_conformance_rtos.c — the OSAL conformance suite on the FreeRTOS backend (osal_freertos.c) over the adapter
 * that answers FreeRTOS's API with the scheduler core (platform/esp_idf/sched/freertos), on the PC port. The calls go
 * suite, osal_freertos.c, adapter, osal_dsched.c, dsched; the lower OSAL's names are changed after its compilation.
 */
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

#include "FreeRTOS.h"
#include "task.h"

#include "osal_conformance.h"

unsigned osal_freertos_task_sem_released(void);
bool osal_freertos_stack_overflow_dispatch(osal_task_t task, const char *name);
void rtos_host_run(void (*make_tasks)(void));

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

static void runner_task(void *arg)
{
    (void)arg;
    int rc = osal_conf_run("test_osal_conformance_rtos", false);
    fflush(stdout);
    _exit(rc);
}

static void make_tasks(void)
{
    if (xTaskCreate(runner_task, "runner", configMINIMAL_STACK_SIZE, NULL, 5, NULL) != pdPASS) {
        abort();
    }
}

int main(void)
{
    alarm(280);
    rtos_host_run(make_tasks);
    return 2;
}
