/* Helpers shared by the S1 simulator tests. */
#ifndef SCHED_TEST_H
#define SCHED_TEST_H

#include <stdint.h>
#include <string.h>

#include "sim.h"
#include "dsched_internal.h"
#include "tassert.h"

#define NC DSCHED_SIM_CORES

static inline void sim_begin(uint32_t seed, const dsched_hooks_t *hooks)
{
    sim_cfg_t c;
    memset(&c, 0, sizeof c);
    c.seed = seed;
    c.hooks = hooks;
    sim_reset(&c);
}

/* Runs to the limit and checks that the simulator found nothing wrong on the way. */
static inline void sim_finish(uint64_t limit_us)
{
    sim_stop_t r = sim_run_until(limit_us);
    CHECK(r == SIM_STOP_TIME);
    CHECK(sim_violation() == NULL);
    if (sim_violation() != NULL) {
        fprintf(stderr, "  violation: %s\n", sim_violation());
    }
}

#define SEEDS 24u

/* A log of small integers, written by tasks in the order they run. */
typedef struct {
    int      v[512];
    unsigned n;
    uint64_t at[512];
} seq_t;

static inline void seq_add(seq_t *s, int x)
{
    if (s->n < 512) {
        s->at[s->n] = sim_now();
        s->v[s->n++] = x;
    }
}

#endif
