/*
 * sim.h — the scheduler simulator (SPEC-SCHED-01 S1; the explorer of S4 and the class tests of S3 sit on it).
 *
 * The simulator is a port of lib/sched (dsched_port.h): the real core runs unchanged, on one host
 * thread, over DSCHED_SIM_CORES virtual cores and virtual time. Tasks run on their own ucontext stacks.
 *
 * What a "step" is. Each virtual core is an activity (a task, or an interrupt handler) that runs, in
 * zero virtual time, until it reaches a choice point, and parks there before doing what it asked for. The
 * choice points are the port calls irq_off, irq_restore (and the instant after it, when a pending
 * interrupt lands), lock, unlock, ipi, idle_wait, and sim_work(). Between two choice points nothing else
 * runs, so everything the activity does there is atomic, as it would be under interrupts-off or under
 * the lock. An interrupt can land only on a core whose interrupts are on, at a choice point: the timer
 * (its one-shot is due), a directed interrupt, the switch handler of dsched_port_switch_request(), and
 * the external ones made by sim_irq() and sim_at().
 *
 * What the driver offers at each point is the list of enabled actions, in a fixed order (by core, then
 * deliver before step): STEP(c) lets core c's activity go on to its next choice point; DELIVER(c) runs
 * the highest pending interrupt on core c (timer, external, directed, switch). A core with a deliverable
 * interrupt has only DELIVER (a pending interrupt cannot wait). The chooser picks one. When no action is
 * enabled, virtual time jumps to the next event: a core's one-shot deadline, the end of a sim_work(), a
 * sim_at(). Kernel code takes no virtual time unless sim_cfg_t.kernel_cost_us says so; otherwise only sim_work() and sleeping do.
 *
 * Every action is appended to a trace. The same seed gives the same trace, byte for byte, and the schedule
 * string (the index chosen at each point with more than one action) given back as `replay` gives the same
 * trace again. The addresses of objects are never printed.
 */
#ifndef DUNEOS_SCHED_SIM_H
#define DUNEOS_SCHED_SIM_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "duneos/dsched.h"

#ifdef __cplusplus
extern "C" {
#endif

#ifndef SIM_MAX_TASKS
#define SIM_MAX_TASKS   128u
#endif
#define SIM_STACK_BYTES 16384u

typedef enum { SIM_STEP = 0, SIM_DELIVER } sim_action_kind_t;

typedef struct {
    sim_action_kind_t kind;
    unsigned          core;
    bool              locked;  /* a step that enters a locked section: independent of local actions of other cores */
    bool              local;   /* touches nothing another core's step can see, apart from the pending flags of its own core:
                                * two local actions, or a local one and a locked-section step, on different cores commute */
} sim_action_t;

/* Returns the index of the action to run, below n. n >= 1. Called at every point, also for n == 1,
 * where the answer must be 0 and is not recorded in the schedule string. */
typedef int (*sim_chooser_t)(unsigned n, const sim_action_t *acts, void *user);

typedef struct {
    uint32_t              seed;        /* the seeded random chooser, used when chooser is NULL and replay does not say */
    const char           *replay;      /* a schedule string from sim_schedule(), or NULL */
    sim_chooser_t         chooser;     /* replaces both, e.g. the explorer's */
    void                 *chooser_user;
    const dsched_hooks_t *hooks;       /* given to dsched_init(); task_dead is wrapped so that the storage is poisoned */
    uint32_t              reaper_period_us;   /* not 0: a task of level 40 that calls dsched_reap_one() this often (until the
                                               * service task of S2 does it); it adds timer interrupts, so 0 is the default */
    uint32_t              kernel_cost_us;     /* not 0: after it takes the lock (one core: masks interrupts) a core spends this long in
                                               * kernel code before its next step, so a window end, a timeout or a timer can come due inside
                                               * a call; the other cores run meanwhile. 0 = kernel code takes no virtual time (S1 to S3) */
} sim_cfg_t;

/* Resets the simulator and calls dsched_init(). Nothing of an earlier run is left. */
void sim_reset(const sim_cfg_t *cfg);

/* Makes a task in the simulator's own storage and stack. From a test before sim_run(), or from a task.
 * `core` is a core or DSCHED_CORE_ANY. Fills a dsched_task_cfg_t with the rest left to `cfg` when given:
 * sim_spawn_cfg() takes everything but stack and stack_size. NULL when the pool is full or the core
 * refuses the configuration. */
dsched_task_t *sim_spawn(const char *name, void (*fn)(void *), void *arg, uint8_t level,
                         dsched_policy_t policy, int core);
dsched_task_t *sim_spawn_cfg(const dsched_task_cfg_t *cfg);

typedef enum {
    SIM_STOP_TIME = 0,     /* virtual time reached the limit */
    SIM_STOP_QUIET,        /* nothing can happen any more: every core sleeps with no event ahead */
    SIM_STOP_LIVELOCK,     /* more than SIM_MAX_STEPS actions without virtual time passing */
    SIM_STOP_VIOLATION     /* an invariant failed: see sim_violation() */
} sim_stop_t;

/* Runs, starting every core (each calls dsched_start()) the first time. Events at the limit itself do
 * not run. Can be called again with a later limit. */
sim_stop_t sim_run_until(uint64_t limit_us);
/* One action, for an explorer that drives the run itself: false when none is enabled. */
bool sim_step_once(void);

uint64_t     sim_now(void);
unsigned     sim_core(void);                    /* the core of the running activity */
uint64_t     sim_steps(void);
unsigned long sim_timer_irqs(unsigned core);   /* timer interrupts delivered to a core */
unsigned long sim_clock_reads(void);           /* calls of dsched_port_now_us(): each is a trip over a chip's slow bus */
const char  *sim_trace(void);                   /* NUL-terminated, grows; valid until the next sim_reset() */
const char  *sim_schedule(void);                /* the choices made so far, "i,j,k" */
const char  *sim_violation(void);               /* the first failed invariant, or NULL */
void         sim_logf(const char *fmt, ...) __attribute__((format(printf, 1, 2)));   /* a line in the trace */

/* From a task: use `us` microseconds of this core; interrupts may land in it. Returns when they are used
 * up, on whatever core the task is then. */
void sim_work(uint64_t us);

/* An external interrupt: fn(arg) runs as an interrupt handler of `core`, when its interrupts are on. */
void sim_irq(unsigned core, void (*fn)(void *), void *arg);
void sim_at(uint64_t time_us, unsigned core, void (*fn)(void *), void *arg);

/* The explorer's hooks. guard(open) is called whenever the running activity changes what it may touch:
 * closed (false) while it holds no lock, so that a page guard can catch an unlocked access. NULL = none. */
extern void (*sim_guard_hook)(bool open);
/* Called just before the simulator hands the host thread to an activity, and just after it comes back. */
extern void (*sim_run_hook)(bool entering);
/* The page-aligned array of task blocks, for a page guard. */
void *sim_task_blocks(size_t *bytes);
bool  sim_lock_held(void);
/* The running activity holds the scheduler lock (on one core: has interrupts masked); the number of times a lock was taken so far. */
bool  sim_in_locked_section(void);
bool  sim_running_handler(void);   /* the running activity is an interrupt handler */
unsigned long sim_lock_epoch(void);
/* The same for the core of the running activity alone: the sections this core opened (on one core: its masked sections). */
unsigned long sim_core_lock_takes(void);
/* A hash of everything the simulator itself keeps that a step can change: time, lock, per-core pending flags and pending operation. */
uint64_t sim_fingerprint(void);
/* A finding made outside the simulator (the page guard): kept as the first violation. */
void sim_report(const char *msg);
/* Every task block in use and not poisoned. Returns how many (at most max). */
unsigned sim_tasks(dsched_task_t **out, unsigned max);
/* True when the run is stuck with a core asleep while its own ready queue holds a task: a lost wake-up. */
const char *sim_check_stuck(void);

/* Fills the storage of a task that has ended with 0xDD and arms the check that nothing writes it again.
 * The default task_dead hook does this; a test that deletes a task calls it right after the delete. */
void sim_poison(dsched_task_t *t);

/* The invariants I1, I3, I5, I6 of dsched_internal.h over every task the simulator made, run after
 * each action. NULL when all hold, else a message. Exposed for tests that break state on purpose. */
const char *sim_check_invariants(void);

#ifdef __cplusplus
}
#endif

#endif
