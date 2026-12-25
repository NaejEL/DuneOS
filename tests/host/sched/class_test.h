/* Helpers of the class tests (SCHED-01 S3): budgets, fairness, placement, accounting. */
#ifndef CLASS_TEST_H
#define CLASS_TEST_H

#include "sched_test.h"

#define MAXT 16u

typedef struct {
    dsched_task_t *t[MAXT];
    unsigned       n;
} tasks_t;

static inline dsched_task_t *tasks_add(tasks_t *ts, dsched_task_t *t)
{
    CHECK(t != NULL);
    if (t != NULL && ts->n < MAXT) {
        ts->t[ts->n++] = t;
    }
    return t;
}

/* AC15: what the tasks consumed plus what the cores idled is every core's elapsed time, to the microsecond. */
static inline void check_accounting(const tasks_t *ts)
{
    uint64_t sum = 0;
    for (unsigned i = 0; i < ts->n; i++) {
        sum += dsched_task_consumed_us(ts->t[i]);
    }
    for (unsigned c = 0; c < NC; c++) {
        sum += dsched_core_idle_us(c);
    }
    CHECK(sum == (uint64_t)NC * sim_now());
    if (sum != (uint64_t)NC * sim_now()) {
        fprintf(stderr, "  accounting: %llu us counted, %llu us elapsed on %d cores\n",
                (unsigned long long)sum, (unsigned long long)NC * sim_now(), NC);
    }
}

static inline dsched_task_cfg_t cfg_of(const char *name, void (*fn)(void *), void *arg, uint8_t level, dsched_policy_t pol, int core)
{
    dsched_task_cfg_t c;
    memset(&c, 0, sizeof c);
    c.name = name;
    c.entry = fn;
    c.arg = arg;
    c.level = level;
    c.policy = (uint8_t)pol;
    c.core = core;
    return c;
}

/* A task that computes for ever. */
static inline void spin_main(void *arg)
{
    (void)arg;
    for (;;) {
        sim_work(500);
    }
}

#endif
