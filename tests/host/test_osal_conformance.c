/*
 * test_osal_conformance.c — runs the OSAL conformance suite on the host
 * backend (osal_pthread.c). The suite itself is osal_conformance_suite.c and the
 * registry and reporting are osal_conformance_runner.c; this file is the main and
 * the two probes the suite reaches the backend through.
 */
#include "osal_conformance.h"

_Static_assert(OSAL_NUM_CORES == 1, "the host run is the single-core path");

unsigned osal_host_task_sem_released(void);
bool osal_host_stack_overflow_dispatch(osal_task_t task, const char *name);

unsigned osal_conf_task_sem_released(void)
{
    return osal_host_task_sem_released();
}

bool osal_conf_overflow_dispatch(osal_task_t task, const char *name)
{
    return osal_host_stack_overflow_dispatch(task, name);
}

bool osal_conf_mutex_inherits(void)
{
    return false;
}

int main(void)
{
    return osal_conf_run("test_osal_conformance", true);
}
