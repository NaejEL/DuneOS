/*
 * explore.h — the explorer of interleavings (SPEC-SCHED-01 S4, AC17-AC19).
 *
 * It runs one scenario over and over on the simulator (sim.h), each time with another order of the
 * actions the simulator offers, and checks the invariants of dsched_internal.h after every step.
 *
 * Search. Depth-first over the actions enabled at each point, by re-running the scenario from the
 * start along the recorded prefix. Reduction: sleep sets. Two actions on different cores are
 * independent when both are core-local steps (interrupt mask changes, an unlock, an idle wait, the
 * entry of an interrupt) or one is local and the other enters a locked section: they commute, so
 * only one order is run. A step that sends a directed interrupt, and any step of task code, is
 * dependent on everything. That is an argument about this simulator's actions, not a proof: the
 * mutations (AC20) are what shows the reduction does not hide a race.
 *
 * "exhaustive" means: every schedule of the reduced search ran, with no bound, no cap on the number
 * of runs and no depth cut. Under a preemption bound the line says "complete at bound N" when every schedule
 * with at most N forced preemptions ran, and "cut" when a cap or a fairness cut stopped it earlier.
 */
#ifndef DUNEOS_SCHED_EXPLORE_H
#define DUNEOS_SCHED_EXPLORE_H

#include <stdbool.h>
#include <stdint.h>

#include "sim.h"
#include "dsched_internal.h"

typedef struct {
    const char *name;
    unsigned    min_cores;        /* the scenario is run only when the build has at least this many cores */
    uint64_t    limit_us;         /* virtual time to run to */
    bool        account;          /* every task is in the simulator's pool and none is deleted: AC15 is checked at the end */
    bool        exhaustive_2core; /* AC17: must be exhaustive on 2 cores in sched-explore */
    const dsched_hooks_t *hooks;  /* for dsched_init(), or NULL */
    void        (*setup)(void);   /* after sim_reset: reset its own state, make objects and tasks */
    const char *(*final)(void);   /* after the run: NULL when what the scenario promises holds */
    uint32_t    kcost_us;         /* sim_cfg_t.kernel_cost_us: not 0 = kernel code takes virtual time, so a timer can come due inside a call */
    bool        full_only;        /* run by `full` and `random`, not by `fast` (a variant of another scenario) */
    bool        long_run;         /* its bound-2 space is the largest of the table: `fast` gives it the budget of a scenario with kernel cost */
} ex_scenario_t;

typedef struct {
    int      max_preempt;         /* forced preemptions allowed; < 0 = no bound */
    bool     sleep_sets;
    uint64_t max_runs;            /* 0 = no cap */
    double   max_seconds;         /* 0 = none; a hit makes the result bounded */
} ex_opts_t;

typedef struct {
    uint64_t runs;                /* schedules that ran to the end */
    uint64_t pruned;              /* runs cut at once because every enabled action was asleep */
    uint64_t steps;
    bool     exhaustive;       /* every schedule of the reduced search ran: no preemption bound removed a choice, no cap, no cut */
    bool     fair;             /* with kernel cost: schedules that starve an enabled core for 192 steps in a row were left out */
    bool     complete;         /* every schedule within the preemption bound ran (what a bounded search can claim) */
    bool     failed;
    char     message[200];
    char     replay[4096];        /* the schedule string of the failure */
    char     trace_tail[2048];
} ex_result_t;

extern const ex_scenario_t ex_scenarios[];
extern const unsigned      ex_scenario_count;

void ex_dfs(const ex_scenario_t *sc, const ex_opts_t *o, ex_result_t *r);
void ex_random(const ex_scenario_t *sc, uint64_t runs, uint32_t seed, ex_result_t *r);
/* Reports a crash (a use after free) with the schedule that led to it and stops with status 1. */
void ex_crash_report(void);
void ex_crash_install(void);
void ex_discard_run(void);   /* from the core's check hook: drop this schedule (a delete on a handle already reaped) */
/* One run of the schedule string `replay`; true when it ends in a failure. */
bool ex_replay(const ex_scenario_t *sc, const char *replay, ex_result_t *r);

/* For scenarios: page-aligned storage for scheduler objects (the page guard watches it). Reset by ex_setup_begin(). */
void *ex_obj(size_t bytes);
/* A task stack: not scheduler state, so the page guard leaves it open. At most four per run. */
void *ex_stack(void);

/* Around scheduler-object initialisation that writes before the object is published (U2): the page guard is open in between. */
void ex_unguarded_begin(void);
void ex_unguarded_end(void);

/* The page guard of the instrumented build (explore_guard.c); nothing in the other build. */
void ex_guard_install(void);
unsigned long ex_guard_exempt_hits(void);
/* A field the core writes once, before the object is shared, and reads without the lock (U7 in dsched_internal.h). */
#ifdef EX_GUARD
void ex_guard_exempt_range(const void *p, size_t n);
void ex_guard_exempt_reset(void);
#else
static inline void ex_guard_exempt_range(const void *p, size_t n) { (void)p; (void)n; }
static inline void ex_guard_exempt_reset(void) {}
#endif

#endif
