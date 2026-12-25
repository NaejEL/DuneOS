/* Helpers of the S2 simulator tests (semaphore, queue, event group, mutex, timers, critical sections). */
#ifndef SCHED_S2_H
#define SCHED_S2_H

#include "sched_test.h"

#define LAST_CORE (NC - 1)

static dsched_task_t s2_svc;
static uint8_t s2_svc_stack[SIM_STACK_BYTES] __attribute__((aligned(16)));

/* The timer-service task of the core, made after sim_reset(): it hands back finished tasks too. */
static inline void s2_service(void)
{
    CHECK_INT(dsched_service_start(&s2_svc, s2_svc_stack, sizeof s2_svc_stack, "timer"), 0);
}

static inline dsched_task_t *s2_spawn(const char *name, void (*fn)(void *), void *arg, uint8_t level, int core)
{
    dsched_task_t *t = sim_spawn(name, fn, arg, level, DSCHED_FIFO, core);
    CHECK(t != NULL);
    return t;
}

static inline void s2_begin(uint32_t seed)
{
    sim_begin(seed, NULL);
    s2_service();
}

#endif
