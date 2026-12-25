/*
 * test_osal_conformance_dsched.c — the unchanged OSAL conformance suite on osal_dsched.c over the
 * scheduler core and its PC port (lib/sched/port/posix): one host thread per core, real time, real
 * preemption. DSCHED_POSIX_CORES picks 1, 2 or 4 cores. The suite runs in a task of the scheduler and
 * ends the process with its status.
 */
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

#include "dsched_posix.h"
#include "osal_conformance.h"

unsigned osal_conf_task_sem_released(void)
{
    return osal_dsched_task_sem_released();
}

bool osal_conf_overflow_dispatch(osal_task_t task, const char *name)
{
    return osal_dsched_stack_overflow_dispatch(task, name);
}

/* The scheduler's mutex donates the waiter's level to its holder (ADR 086). */
bool osal_conf_mutex_inherits(void)
{
    return true;
}

/* Above every helper task of the suite (priority 1 to 3), so its own waits are what lets one run. */
#define RUNNER_PRIORITY 5

/* A hang is a failure: the process dies instead of waiting for the harness. */
#define RUN_LIMIT_S 280u

static void runner_task(void *arg)
{
    (void)arg;
    char title[64];
    snprintf(title, sizeof title, "test_osal_conformance_dsched_%d", OSAL_NUM_CORES);
    int rc = osal_conf_run(title, false);
    dsched_posix_exit(rc);
}

static void setup(void *arg)
{
    (void)arg;
    if (osal_dsched_start() != 0) {
        fprintf(stderr, "cannot start the timer service\n");
        exit(2);
    }
    osal_task_config_t cfg = {
        .name = "runner", .func = runner_task, .stack_size = OSAL_CONF_STACK,
        .priority = RUNNER_PRIORITY, .core_id = OSAL_CORE_ANY,
    };
    if (osal_task_create(&cfg, NULL) != 0) {
        fprintf(stderr, "cannot create the runner task\n");
        exit(2);
    }
}

int main(void)
{
    alarm(RUN_LIMIT_S);
    dsched_posix_run(osal_dsched_hooks(), setup, NULL);
}
