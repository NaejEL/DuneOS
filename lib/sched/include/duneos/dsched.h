/*
 * duneos/dsched.h — DuneOS's own scheduler core: the public interface (ADR 086, SPEC-SCHED-01).
 *
 * Pure C17. No allocation: the caller owns every object, so this header defines them. Only
 * <stdint.h>, <stdbool.h>, <stddef.h> and this library's own headers are used.
 * `int` calls return 0 or the negative of a DSCHED_E* code below (ADR 001's shape; this library
 * includes no <errno.h>, so the OSAL backend maps the codes to errno). Times are microseconds, 64 bits, from
 * dsched_port_now_us(); a timeout of DSCHED_FOREVER never ends, 0 never blocks.
 *
 * Who may call what:
 *   task      a call made by a task, interrupts on, no critical section.
 *   isr       callable from an interrupt handler of a core, and from a task.
 *   any       task or isr. Nothing here blocks in an isr; a blocking call made there is a bug and
 *             stops in dsched_port_panic().
 * No call is made inside an OSAL critical section unless it says "isr": a wake made inside one
 * switches at the outermost exit, never before (the pending switch waits for interrupts).
 *
 * The files and what each one owns are listed in dsched_internal.h. A field below carries the name
 * of its owner file; nobody else writes it. Every field of every object is read and written under
 * the scheduler lock, except the exceptions listed under "Atomics and unlocked reads" in
 * dsched_internal.h. A caller never touches a field: it calls.
 */
#ifndef DUNEOS_DSCHED_H
#define DUNEOS_DSCHED_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "duneos/dsched_port.h"

#ifdef __cplusplus
extern "C" {
#endif

/* --- Compile-time defaults (ADR 086, spec section 3) ---------------------------------------- */

#define DSCHED_SLICE_UNIT_US     64u
#ifndef DSCHED_SLICE_US
#define DSCHED_SLICE_US          10000u   /* RR and ordinary slice */
#endif
#ifndef DSCHED_BUDGET_PERMILLE
#define DSCHED_BUDGET_PERMILLE   950u     /* FIFO/RR budget: 950 ms per 1000 ms */
#endif
#ifndef DSCHED_BUDGET_PERIOD_US
#define DSCHED_BUDGET_PERIOD_US  1000000u
#endif
#ifndef DSCHED_MUTEX_CHAIN_MAX
#define DSCHED_MUTEX_CHAIN_MAX   4u       /* inheritance follows at most this many mutexes: each level costs ~100 cycles under the lock, and the kernel nests two or three */
#endif

#define DSCHED_FOREVER           UINT64_MAX

/* A 64-bit field of an object that the 32-bit chips would align to 8 bytes: aligned to 4 instead, so
 * the object sizes below hold (task 112 B, timer 32 B). The compiler loads it as two words. */
typedef uint64_t dsched_u64_t __attribute__((aligned(4)));

/* Error codes, to be returned negated. The values are Linux's; the OSAL backend maps each to errno. */
#define DSCHED_EPERM        1
#define DSCHED_EBUSY       16
#define DSCHED_EINVAL      22
#define DSCHED_EDEADLK     35
#define DSCHED_EOVERFLOW   75
#define DSCHED_ETIMEDOUT  110

/* --- Levels (one 8-bit number, the higher wins) -------------------------------------------- */

#define DSCHED_LEVEL_IDLE            0u   /* one idle task per core, made by dsched_start() */
#define DSCHED_LEVEL_ORDINARY        1u   /* class "ordinary": fair, ordered by weighted consumed time */
#define DSCHED_LEVEL_SERVICE_MIN     2u   /* 2..31: kernel services, FIFO or RR, trusted, no budget */
#define DSCHED_LEVEL_SERVICE_MAX    31u
#define DSCHED_LEVEL_TIMER_SERVICE  40u   /* the timer-service task, FIFO */
#define DSCHED_LEVEL_HARD_MIN       64u   /* 64..95: hard, app, FIFO or RR, always with a budget */
#define DSCHED_LEVEL_HARD_MAX       95u
#define DSCHED_LEVEL_RADIO_MIN     128u   /* 128..159: hard, radio, FIFO, trusted, no budget */
#define DSCHED_LEVEL_RADIO_MAX     159u

/* OSAL priority p (1..osal_max_priority()) is level p + 1; osal_max_priority() is 30 (Q3). */
#define DSCHED_LEVEL_FROM_OSAL(p)    ((uint8_t)((p) + 1u))

/* --- Policies ------------------------------------------------------------------------------ */

typedef enum {
    DSCHED_FIFO = 0,       /* runs until it blocks or a higher level preempts; keeps its place when preempted */
    DSCHED_RR,             /* as FIFO, and goes behind its equals when its slice ends */
    DSCHED_ORDINARY        /* level 1 only; slice shared with the others of the class */
} dsched_policy_t;

/* --- Placement ------------------------------------------------------------------------------ */

#define DSCHED_CORE_ANY    (-1)      /* "no core asked for": the home comes from the role, and the task is marked "any" */

typedef enum {
    DSCHED_ROLE_APP = 0,   /* home is DSCHED_ROLE_CORE_APP */
    DSCHED_ROLE_IO         /* home is DSCHED_ROLE_CORE_IO */
} dsched_role_t;

/* --- Intrusive lists. Every list is circular with its head embedded in the owner; an empty list
 *     points at itself. All list functions are in dsched_internal.h. ------------------------- */

typedef struct dsched_node {
    struct dsched_node *next;
    struct dsched_node *prev;
} dsched_node_t;

/* A list of waiting tasks, ordered by level (highest first), then by arrival. */
typedef struct dsched_waitq {
    dsched_node_t head;                           /* dsched.c */
} dsched_waitq_t;

/* --- Timer-queue entry: the part of a task or of a timer that sits in a core's timer queue --- */

typedef enum {
    DSCHED_TQ_TASK = 0,    /* the timeout of a blocked or sleeping task */
    DSCHED_TQ_TIMER        /* a dsched_timer_t */
} dsched_tq_kind_t;

typedef enum {
    DSCHED_TQ_IDLE = 0,    /* in no queue */
    DSCHED_TQ_ARMED,       /* in the timer queue of core `core` */
    DSCHED_TQ_FIRED        /* a timer that expired, waiting in the service's list (timers only) */
} dsched_tq_state_t;

typedef struct dsched_tq {
    dsched_node_t  node;                          /* dsched_timer.c; sorted by deadline, earliest first */
    dsched_u64_t   deadline;                      /* dsched_timer.c; absolute µs */
    uint8_t        kind;                          /* dsched_tq_kind_t, fixed at init */
    uint8_t        state;                         /* dsched_tq_state_t */
    uint8_t        core;                          /* the queue it is in, while ARMED */
    uint8_t        spare;
} dsched_tq_t;

/* --- Tasks ---------------------------------------------------------------------------------- */

typedef enum {
    DSCHED_ST_FREE = 0,    /* never initialised, or deleted; one that ended itself is still read until its task_dead
                            * hook has returned: see dsched_task_wait_dead() */
    DSCHED_ST_READY,       /* may run: in its home core's ready queue, or current on a core (on_core != 0) */
    DSCHED_ST_BLOCKED,     /* in a wait list and/or a timeout queue; still current until its switch (on_core != 0) */
    DSCHED_ST_SUSPENDED,   /* stopped by dsched_task_suspend(); in no list; still current until its switch */
    DSCHED_ST_ZOMBIE       /* ended itself; waits for dsched_reap_one() to hand its storage back */
} dsched_state_t;

/* Why a blocked task ran again. Written by the waker, read by the task when it runs. */
typedef enum {
    DSCHED_WAKE_NONE = 0,
    DSCHED_WAKE_EVENT,     /* an object woke it: give, unlock, send, set */
    DSCHED_WAKE_TIMEOUT,   /* its deadline came first */
    DSCHED_WAKE_STOP       /* suspended or woken for a stop: it must check again */
} dsched_wake_t;

/* Fields the class code owns (S3). Contents may change in one announced commit. */
typedef struct dsched_cls {
    dsched_u64_t vtime;                           /* ordinary: weighted consumed time */
    uint32_t budget_us;                           /* hard app: budget per window; 0 = none (trusted) */
    uint32_t period_us;                           /* length of the budget window */
    uint32_t left_us;                             /* budget left in this window */
    uint32_t window_end_us;                       /* low 32 bits of the window's end (48 bits with window_end_hi) */
    uint16_t window_end_hi;                       /* bits 32 to 47 of it; compared with a signed 48-bit difference */
    uint16_t overruns;                            /* budgets spent so far */
    int8_t   nice;                                /* -20..19 */
    uint8_t  flags;                               /* DSCHED_CF_* in dsched_internal.h */
    uint16_t spare;
} dsched_cls_t;

typedef void (*dsched_entry_t)(void *arg);

typedef struct dsched_task {
    dsched_node_t   link;                         /* dsched.c: READY queue or one wait list, never both */
    dsched_tq_t     tq;                           /* dsched_timer.c: timeout entry, kind DSCHED_TQ_TASK */
    void           *sp;                           /* dsched.c: saved context, valid while on no core */
    uint8_t        *stack_base;                   /* dsched.c: lowest address; the guard words are here */
    uint32_t        stack_size;                   /* dsched.c */
    dsched_waitq_t *wait;                         /* dsched.c: the list `link` is in, or NULL */
    struct dsched_mutex *held;                    /* dsched_sync.c: mutexes this task owns, newest first */
    uint32_t        wait_arg;                     /* dsched_sync.c: what the wait needs (event bits, flags) */
    void           *user;                         /* the OSAL backend's word: osal_task_sem and its state */
    const char     *name;                         /* dsched.c */
    uint8_t         state;                        /* dsched.c: dsched_state_t */
    uint8_t         wake;                         /* dsched.c: dsched_wake_t */
    uint8_t         level;                        /* dsched.c: level the queues use: max(base, inh) */
    uint8_t         base;                         /* dsched_class.c: own level now (demoted: DSCHED_LEVEL_ORDINARY) */
    uint8_t         inh;                          /* dsched_sync.c: level inherited from waiters, 0 if none */
    uint8_t         policy;                       /* dsched.c: dsched_policy_t */
    uint8_t         wait_kind;                    /* dsched_sync.c: what `wait` belongs to (DSCHED_WK_*) */
    uint8_t         flags;                        /* dsched.c: DSCHED_TF_* in dsched_internal.h */
    uint8_t         home;                         /* dsched.c: the core whose queue holds it when READY */
    uint8_t         allowed;                      /* dsched_class.c: set of cores, bit n = core n */
    uint8_t         on_core;                      /* dsched.c: 0 = on no core, else core + 1: it is current there */
    uint8_t         slice_left;                   /* dsched.c: what a preempted RR or ordinary task has left of its slice, in
                                                   * DSCHED_SLICE_UNIT_US, 0 = a whole one; saturates at 255 */
    dsched_u64_t    consumed_us;                  /* dsched_class.c */
    dsched_cls_t    cls;                          /* dsched_class.c */
} dsched_task_t;

typedef struct {
    const char     *name;                         /* kept, not copied */
    dsched_entry_t  entry;                        /* never returns; if it does, the port's first context calls dsched_task_exit() */
    void           *arg;
    void           *stack;                        /* caller-owned, at least DSCHED_STACK_MIN bytes, aligned for the port */
    uint32_t        stack_size;                   /* bytes */
    uint8_t         level;                        /* a DSCHED_LEVEL_* value */
    uint8_t         policy;                       /* dsched_policy_t; ORDINARY needs level 1 and nothing else does */
    int8_t          nice;                         /* ordinary only, -20..19 */
    uint8_t         role;                         /* dsched_role_t, used when core is DSCHED_CORE_ANY */
    int             core;                         /* a core, or DSCHED_CORE_ANY; a core that does not exist is ANY */
    uint8_t         allowed;                      /* set of cores; 0 = the core asked for, or all of them for ANY */
    uint32_t        budget_us;                    /* per period_us; required for DSCHED_LEVEL_HARD_*, 0 elsewhere */
    uint32_t        period_us;                    /* 0 = DSCHED_BUDGET_PERIOD_US */
    void           *user;                         /* stored in dsched_task_t.user */
} dsched_task_cfg_t;

/* Lowest stack the core accepts: the saved context of the port, the guard words and a few frames. */
#define DSCHED_STACK_MIN   (DSCHED_PORT_CTX_BYTES + 256u)

/* --- Hooks: what the backend gives the core. All may be NULL. -------------------------------- */

typedef struct {
    /* Hand-back of the storage of a finished task (a self-delete), called by dsched_reap_one() in
     * the service task, lock released. The task runs on no core and nothing refers to it. */
    void (*task_dead)(dsched_task_t *t);
    /* C14. Called from the switch that found the guard words damaged, interrupts off, lock
     * released. false, or no hook: dsched_port_panic(). */
    bool (*stack_overflow)(dsched_task_t *t);
    /* A hard task spent its budget (S3). Interrupt context, lock released. */
    void (*budget_overrun)(dsched_task_t *t);
    /* C19. Called on each pass of core 0's idle task, interrupts on, nothing held. */
    void (*idle)(void);
} dsched_hooks_t;

/* --- Core (dsched.c) ------------------------------------------------------------------------- */

/* Resets all state, once, before any other call; core 0 only; interrupts off. `hooks` is kept by
 * pointer and must outlive the scheduler; NULL = no hook. */
void dsched_init(const dsched_hooks_t *hooks);

/* Starts this core. Called with interrupts off, once per core, after dsched_init() (core 0 first).
 * Makes the core's idle task from the given stack and enters the scheduler: it does not return. Tasks
 * made before or after are placed as usual. A core that has not started is never sent an interrupt. */
void dsched_start(void *idle_stack, uint32_t idle_stack_size);

/* any, before or after dsched_start(). Makes the task READY at once; it may preempt. 0, -DSCHED_EINVAL (no
 * entry, stack too small or unaligned, level and policy that do not go together, a hard app task
 * with no budget). */
int dsched_task_init(dsched_task_t *t, const dsched_task_cfg_t *cfg);

/* task. The calling task ends. Does not return. Its storage comes back through hooks->task_dead. */
void dsched_task_exit(void) __attribute__((noreturn));

/* task. C2 and C20, for a task other than the caller. suspend: returns once the task runs on no core
 * (it was in a wait: it leaves the wait list and its deadline stays with the call, which tries again
 * when resumed); no effect on a task already suspended. resume: nothing for a task that is not suspended.
 * delete: stops it as suspend does, takes it out of every list, then returns; the caller owns the
 * storage again and nothing in the core refers to it. A task that holds mutexes is not deleted by
 * the kernel (C2): see dsched_sync.c for what the core does when it is. t == NULL (the caller) is
 * dsched_task_exit() for delete and a stop until resumed for suspend. -DSCHED_EINVAL for a task that is
 * FREE or ZOMBIE; never called in a critical section (C9). */
int  dsched_task_suspend(dsched_task_t *t);
void dsched_task_resume(dsched_task_t *t);
int  dsched_task_delete(dsched_task_t *t);

/* task. After dsched_task_delete() answered -DSCHED_EINVAL for a task that was ending itself or was claimed by
 * another deleter (ZOMBIE): returns once the task is reaped (FREE), polling with a short sleep. Only for a task
 * block and stack the caller owns and keeps: once reaped, storage that hooks->task_dead frees must not be read.
 * Never called in a critical section. */
void dsched_task_wait_dead(const dsched_task_t *t);

/* task. Behind the equals of its level, or sorted again by consumed time (ordinary). */
void dsched_yield(void);

/* task. Sleeps at least `us` microseconds, or until the absolute time (µs of dsched_port_now_us()).
 * Neither ends early: a suspend and resume in between does not shorten it. */
void dsched_sleep_us(uint64_t us);
void dsched_sleep_until_us(uint64_t deadline_us);

/* any. The task running on the calling core, or NULL before dsched_start(). */
dsched_task_t *dsched_current(void);

/* The stack guard. Each task stack starts with DSCHED_STACK_GUARD_WORDS words that the core fills at creation and
 * looks at on every switch; the lowest address the task may use is stack_base + DSCHED_STACK_GUARD_BYTES, which is
 * what a port with a hardware limit register (PSPLIM) programs, so a push stopped by it never touches them. */
#define DSCHED_STACK_GUARD_WORDS  4u
#define DSCHED_STACK_GUARD_BYTES  (DSCHED_STACK_GUARD_WORDS * 4u)

/* port, from the fault handler of a hardware stack-limit stop (CFSR.STKOF), once per fault, in a handler above
 * the interrupt mask: the lock may be held by this very core, so this takes nothing, calls no hook and touches
 * no list. It marks this core's current task as having lost its frame, and the port then pends the switch.
 * dsched_switch() does the rest: it does NOT store the sp it is given, calls hooks->stack_overflow(t) (lock
 * released, interrupts off, the task is still held by this core), then ends the task as task_exit() would:
 * its mutexes and handed results are given back, it is queued as a zombie and the service task reaps it
 * (hooks->task_dead). A task that never ran again cannot be resumed: the claim of a delete has the same effect.
 * A fault of an idle task or of the service task is fatal (dsched_port_panic) after the hook has named it.
 * The caller guarantees that the faulting task was running with interrupts on; a fault with them off is not
 * ours to handle. Per core: two cores faulting at once each mark their own. */
void dsched_stack_fault(void);

/* any. Free bytes left on the stack: the lowest the stack ever was, from the fill pattern. UINT32_MAX
 * when the guard words are damaged. C13. */
uint32_t dsched_task_stack_free(const dsched_task_t *t);

/* task, in the service task. Hands one finished task's storage back through hooks->task_dead.
 * true when it did one, false when none was ready (or its core had not yet left it). */
bool dsched_reap_one(void);

/* --- Time and accounting (dsched_timer.c, dsched_class.c) ------------------------------------ */

uint64_t dsched_now_us(void);                                      /* any */
uint64_t dsched_task_consumed_us(const dsched_task_t *t);          /* any: what it has run, the part now running included */
uint64_t dsched_core_idle_us(unsigned core);                       /* any */
uint32_t dsched_task_overruns(const dsched_task_t *t);             /* any */

/* --- Software timers (dsched_service.c) ------------------------------------------------------ */

typedef void (*dsched_timer_cb_t)(void *arg);

typedef struct dsched_timer {
    dsched_tq_t        tq;                        /* dsched_timer.c; kind DSCHED_TQ_TIMER */
    dsched_timer_cb_t  cb;                        /* dsched_service.c */
    void              *arg;                       /* dsched_service.c */
    uint32_t           period_us;                 /* dsched_service.c; 0 = one-shot */
} dsched_timer_t;

/* The callbacks run in the timer-service task, never in an interrupt. */
void dsched_timer_init(dsched_timer_t *tm, dsched_timer_cb_t cb, void *arg);
/* any. Starts the timer on the calling core: it fires `delay_us` later and then, when period_us is
 * not 0, every period_us (no earlier than due, a missed period is skipped, not repeated). A running
 * timer is re-armed. After dsched_timer_stop() returns the callback is not started again, whichever
 * core the timer was expiring on; one already running is not interrupted. 0, -DSCHED_EINVAL. */
int  dsched_timer_start(dsched_timer_t *tm, uint64_t delay_us, uint32_t period_us);
int  dsched_timer_stop(dsched_timer_t *tm);
bool dsched_timer_active(const dsched_timer_t *tm);

/* Makes the timer-service task (level DSCHED_LEVEL_TIMER_SERVICE, FIFO, trusted, any core) in the
 * caller's storage. Before this, a timer that expires waits. 0 or -DSCHED_EINVAL. */
int  dsched_service_start(dsched_task_t *t, void *stack, uint32_t stack_size, const char *name);

/* --- Semaphores (dsched_sync.c) -------------------------------------------------------------- */

typedef struct dsched_sem {
    dsched_waitq_t wq;                            /* dsched.c; waiters */
    uint32_t       count;                         /* dsched_sync.c */
    uint32_t       max;                           /* dsched_sync.c */
} dsched_sem_t;

void dsched_sem_init(dsched_sem_t *s, uint32_t max, uint32_t initial);
/* task. 0, or -DSCHED_ETIMEDOUT. A task stopped while it waits does not take the count; when resumed it takes it
 * or waits again with what is left of its deadline. A task that another core has stopped or deleted while it is in a
 * critical section takes nothing and gets -DSCHED_ETIMEDOUT (-DSCHED_EBUSY for a trylock): the stop is taken when
 * the section ends. The same holds for mutex_lock, queue_receive and evgrp_wait. */
int  dsched_sem_take(dsched_sem_t *s, uint64_t timeout_us);
/* any. 0, or -DSCHED_EOVERFLOW at max. Wakes at most one waiter, the highest level, the oldest. */
int  dsched_sem_give(dsched_sem_t *s, bool *woke_higher);
/* any. The waiters of a destroyed object must not exist; checked, not repaired. */
void dsched_sem_deinit(dsched_sem_t *s);

/* --- Mutexes (dsched_sync.c): priority inheritance ------------------------------------------- */

typedef struct dsched_mutex {
    dsched_waitq_t       wq;                      /* dsched.c; waiters, by level */
    dsched_task_t       *owner;                   /* dsched_sync.c */
    struct dsched_mutex *next_held;               /* dsched_sync.c: the owner's list */
    uint16_t             depth;                   /* dsched_sync.c: lock count of a recursive mutex */
    uint8_t              recursive;               /* dsched_sync.c */
    uint8_t              pad;
} dsched_mutex_t;

void dsched_mutex_init(dsched_mutex_t *m, bool recursive);
/* task. 0, -DSCHED_ETIMEDOUT, -DSCHED_EBUSY (trylock), -DSCHED_EDEADLK (a non-recursive mutex locked again by its owner). */
int  dsched_mutex_lock(dsched_mutex_t *m, uint64_t timeout_us);
int  dsched_mutex_unlock(dsched_mutex_t *m);      /* -DSCHED_EPERM when the caller is not the owner */
void dsched_mutex_deinit(dsched_mutex_t *m);

/* --- Queues (dsched_sync.c): FIFO, items copied --------------------------------------------- */

typedef struct dsched_queue {
    dsched_waitq_t rq;                            /* dsched.c; tasks waiting for an item */
    dsched_waitq_t sq;                            /* dsched.c; tasks waiting for room */
    uint8_t       *buf;                           /* dsched_sync.c; length * item_size bytes, caller-owned */
    uint16_t       item_size;                     /* dsched_sync.c */
    uint16_t       length;                        /* dsched_sync.c */
    uint16_t       head;                          /* dsched_sync.c */
    uint16_t       count;                         /* dsched_sync.c */
} dsched_queue_t;

/* The item is copied with the scheduler lock held, a byte at a time: about 7 estimated cycles a byte, so 160 B
 * is about 1,100 of the 2,400 cycles that no hold of the lock may pass, with the rest of the call. A copy outside
 * the lock would need a slot reserved for a copier that another core may stop or delete half way, which leaks
 * the slot or hands out a half-written item: a bound on the size is the simpler rule, and a larger payload goes
 * by pointer. -DSCHED_EINVAL from dsched_queue_init() above it. The kernel's largest item, a mailbox message, is
 * 132 B. */
#ifndef DSCHED_QUEUE_ITEM_MAX
#define DSCHED_QUEUE_ITEM_MAX    160u
#endif
int  dsched_queue_init(dsched_queue_t *q, void *buf, uint32_t item_size, uint32_t length);
/* task for a non-zero timeout; any for 0. -DSCHED_ETIMEDOUT when full (send) or empty (receive) in time. */
int  dsched_queue_send(dsched_queue_t *q, const void *item, bool front, uint64_t timeout_us, bool *woke_higher);
int  dsched_queue_receive(dsched_queue_t *q, void *item, uint64_t timeout_us);
void dsched_queue_deinit(dsched_queue_t *q);

/* --- Event groups (dsched_sync.c): the low 24 bits ------------------------------------------- */

#define DSCHED_EVGRP_BITS  0x00FFFFFFu

typedef struct dsched_evgrp {
    dsched_waitq_t wq;                            /* dsched.c */
    uint32_t       bits;                          /* dsched_sync.c */
} dsched_evgrp_t;

void dsched_evgrp_init(dsched_evgrp_t *g);
/* any; -DSCHED_EINVAL above 24 bits. Takes the lock once to scan and once for each waiter it wakes, and keeps the
 * interrupts of the calling core off through all of them (a waiter list on its own stack must not be left behind by a
 * stop): with 32 waiters that is the time project/sched-figures.md gives, and a handler or a critical section of that
 * core waits for it. The other cores wait for one hold at a time. */
int  dsched_evgrp_set(dsched_evgrp_t *g, uint32_t bits, bool *woke_higher);
int  dsched_evgrp_clear(dsched_evgrp_t *g, uint32_t bits);                     /* any */
uint32_t dsched_evgrp_get(dsched_evgrp_t *g);                                  /* any */
/* task. 0 when the condition held, -DSCHED_ETIMEDOUT, -DSCHED_EINVAL. *out_bits (optional) is the value when the wait
 * ended, before clear_on_exit cleared the bits waited for. */
int  dsched_evgrp_wait(dsched_evgrp_t *g, uint32_t bits, bool clear_on_exit, bool wait_all,
                       uint64_t timeout_us, uint32_t *out_bits);
/* No task may start waiting on the group once its deinit has begun: the waiters are woken in batches with the lock
 * released between them, and a task that joins meanwhile is not woken. */
void dsched_evgrp_deinit(dsched_evgrp_t *g);

/* --- Counters (dsched.c, dsched_sync.c): read by tests and by the figures -------------------- */

typedef struct {
    uint32_t switches;                            /* dsched_switch() calls that changed the task */
    uint32_t chain_limit_hits;                    /* inheritance stopped at DSCHED_MUTEX_CHAIN_MAX */
    uint32_t timer_irqs;                          /* dsched_on_timer() calls */
    uint32_t ipis;                                /* dsched_port_ipi() calls */
} dsched_stats_t;

dsched_stats_t dsched_stats(void);                /* any */

/* --- What the chip calls (dsched_port.h lists what it provides) ------------------------------ */

void  dsched_on_timer(void);                      /* from this core's timer interrupt */
void  dsched_on_ipi(void);                        /* from this core's directed interrupt */
/* From the port's switch handler, after it saved the outgoing context completely and left that
 * task's stack, interrupts off. `saved` is what it saved (NULL when no task was current: the first
 * entry of a core). Returns the saved context of the task to run, which the port restores; the lock
 * is not held on return. */
void *dsched_switch(void *saved);

#ifdef __cplusplus
}
#endif

#endif /* DUNEOS_DSCHED_H */
