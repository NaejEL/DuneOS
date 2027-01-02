/*
 * dsched_internal.h — shared by the files of lib/sched, not public (ADR 086).
 *
 * The lock (one core: the interrupt mask alone)
 *   R1  Every field is read and written with the lock held, except the U lines at the end.
 *   R2  A _locked function never takes the lock.
 *   R3  Hooks, timer callbacks and task entries run with the lock released.
 *   R4  The scheduler lock is taken last, after any lock of the caller.
 *   R5  Several wakes or expiries: one, dsched_relock(), then look at the list head again. Nothing read
 *       before a relock is still true after it.
 *   R6  A wake: out of the lists, state, home queue (unless still current), then the notice.
 *   R7  A core arms its own timer only; another core is told by an interrupt.
 *   R8  Unlock before interrupts come back on.
 *   R9  Every change of a queue or of a current task offers the first "any" task to the idle cores.
 *
 * Where a task is
 *   place    state      on_core   link in         timeout         wait
 *   queued   READY      0         rq[home]        -               NULL, or a handed result
 *   current  READY      core + 1  -               -               as queued
 *   waiting  BLOCKED    any       the wait list   if timed        the object; NULL for a sleep
 *   stopped  SUSPENDED  any       -               -               NULL
 *   ended    ZOMBIE     any       zombies         -               NULL (in no list when a delete claimed it)
 *   free     FREE       0         -               -               NULL
 *
 *   I1  A task is in one place only; a current task is in no ready queue.
 *   I2  on_core changes only in dsched_switch(). A task stopped or blocked stays current until then.
 *   I3  Queues are ordered by level, then arrival; timer queues by deadline.
 *   I4  level == max(base, inh).
 *   I5  The one-shot is never later than the core's next event.
 *   I6  A core runs the highest task it may run, or a switch is on its way.
 *   L1-L3  A level changes through dsched_setlevel_locked(), which also moves the task.
 *
 * A waker gives the result to the waiter (DSCHED_WK_HANDED): nobody can take it in between, and a stop or a
 * delete gives it back. delete claims its victim (ZOMBIE) before it waits, so only the deleter frees it, and it
 * waits masked so that it cannot be stopped half way. dsched_gate_locked() keeps a stopped task from taking
 * anything; a masked caller cannot leave its core, so there the call answers "nothing available".
 */
#ifndef DUNEOS_DSCHED_INTERNAL_H
#define DUNEOS_DSCHED_INTERNAL_H

#include "duneos/dsched.h"

/* --- Flags ----------------------------------------------------------------------------------- */

#define DSCHED_TF_ANY      0x01u   /* may run on any allowed core: an idle core may take it (N > 1) */
#define DSCHED_TF_TAIL     0x02u   /* behind its equals at the next requeue (a yield, the end of a slice); cleared by it */
#define DSCHED_TF_IDLE     0x04u   /* a core's idle task */

#define DSCHED_CF_DEMOTED  0x01u   /* hard task out of budget: runs as ordinary until its window ends (dsched_class.c) */
#define DSCHED_CF_TRUSTED  0x02u   /* never demoted: services and radio (dsched_class.c) */

/* What task.wait belongs to (task.wait_kind). */
#define DSCHED_WK_NONE     0u      /* a sleep: no list, a deadline only */
#define DSCHED_WK_OBJ      1u      /* semaphore, queue, event group */
#define DSCHED_WK_MUTEX    2u      /* a dsched_mutex_t: dsched_sync.c follows the owner */
#define DSCHED_WK_HANDED   0x80u   /* or-ed into wait_kind by dsched_sync.c: a waker handed this task its result and took it
                                    * out of the list; `wait` still names the object until the task takes the result.
                                    * The task is in no wait list: dsched.c never removes it from one. */

/* --- State ----------------------------------------------------------------------------------- */

/* Reapers whose hook may run at the same time. A reaper that finds them all busy waits for one. */
#define DSCHED_REAP_SLOTS 4u

typedef struct dsched_core {
    dsched_node_t  rq;             /* ready queue head: READY tasks whose home is this core, including its idle task */
    dsched_node_t  tq;             /* timer queue head: dsched_tq_t entries armed on this core */
    dsched_task_t *cur;            /* NULL until this core's first switch */
    uint64_t       armed;         /* deadline given to dsched_port_timer_arm(), UINT64_MAX when disarmed */
    uint64_t       slice_end;     /* end of cur's slice, UINT64_MAX when none runs (dsched.c, dsched_timer.c) */
    uint64_t       stamp_us;      /* time cur was switched in (dsched_class.c) */
    uint64_t       idle_us;       /* time spent in the idle task (dsched_class.c) */
    uint8_t        started;       /* dsched_start() ran on this core */
    volatile uint8_t fault;       /* dsched_stack_fault(): cur's frame was lost, written without the lock */
    uint8_t        stolen;        /* cur was taken from another core's queue: it ranks as idle on this core */
    uint8_t        steal_next;    /* the core whose queue this core looks at first when it looks for a task to steal (dsched_class.c) */
    uint16_t       epoch;         /* counts the switches of this core: a task seen current at one epoch has left when it changes */
    dsched_task_t  idle;          /* the idle task block; its stack is the caller's */
    uint64_t       dem_next;      /* lower bound of the next window end of a demoted task of rq (dsched_class.c) */
    dsched_node_t *dem_cur;       /* the next node of rq for the walk of the demoted tasks, NULL between two walks (dsched_class.c) */
} dsched_core_t;

typedef struct dsched_sys {
    dsched_core_t        core[DSCHED_NUM_CORES];
    const dsched_hooks_t *hooks;      /* never NULL after dsched_init(): points to an empty set at worst */
    dsched_node_t        zombies;     /* ZOMBIE tasks, by task.link, oldest first */
    dsched_node_t        fired;       /* expired timers, by tq.node, in order of expiry (dsched_service.c) */
    dsched_task_t       *service;     /* the timer-service task, NULL before dsched_service_start() */
    dsched_stats_t       stats;
    const dsched_task_t *reaping[DSCHED_REAP_SLOTS]; /* tasks whose hooks->task_dead runs now: their block is read until it returns (dsched.c) */
} dsched_sys_t;

extern dsched_sys_t dsched_g;

/* --- Lists ----------------------------------------------------------------------------------- */

static inline void dsched_list_init(dsched_node_t *h)           { h->next = h; h->prev = h; }
static inline bool dsched_list_empty(const dsched_node_t *h)    { return h->next == h; }
static inline void dsched_list_add_after(dsched_node_t *pos, dsched_node_t *n)
{
    n->next = pos->next;
    n->prev = pos;
    pos->next->prev = n;
    pos->next = n;
}
static inline void dsched_list_add_tail(dsched_node_t *h, dsched_node_t *n) { dsched_list_add_after(h->prev, n); }
static inline void dsched_list_remove(dsched_node_t *n)
{
    n->prev->next = n->next;
    n->next->prev = n->prev;
    n->next = n;
    n->prev = n;
}
static inline bool dsched_node_linked(const dsched_node_t *n)   { return n->next != n; }

#define DSCHED_CONTAINER(type, member, p) ((type *)((char *)(p) - offsetof(type, member)))
#define DSCHED_TASK_OF_LINK(n)  DSCHED_CONTAINER(dsched_task_t, link, (n))

/* --- Lock and interrupts --------------------------------------------------------------------- */

static inline dsched_irq_t dsched_lock(void)
{
    dsched_irq_t s = dsched_port_irq_off();
#if DSCHED_NUM_CORES > 1
    dsched_port_lock();
#endif
    return s;
}

static inline void dsched_unlock(dsched_irq_t s)
{
#if DSCHED_NUM_CORES > 1
    dsched_port_unlock();
#endif
    dsched_port_irq_restore(s);
}

/* For the idle loop: no window between its test for work and its wait. */
static inline void dsched_unlock_keep_irq(void)
{
#if DSCHED_NUM_CORES > 1
    dsched_port_unlock();
#endif
}

/* At the top of every call that takes something, and after each wait: a stopped task leaves its core here. */
bool dsched_gate_locked(dsched_irq_t *s);

/* R5: let the others in, then start again. A pending switch, timer or directed interrupt may run here. */
static inline void dsched_relock(dsched_irq_t *s)
{
    dsched_unlock(*s);
    *s = dsched_lock();
}

#ifdef DSCHED_CHECKS
/* Provided by the test build: stops when the lock (or, with one core, the interrupt mask) is not held. */
void dsched_check_locked(const char *fn);
#define DSCHED_ASSERT_LOCKED()  dsched_check_locked(__func__)
#else
#define DSCHED_ASSERT_LOCKED()  ((void)0)
#endif

#define DSCHED_BUG(why)  dsched_port_panic(why)
#ifdef DSCHED_CHECKS
#define DSCHED_INVARIANT(cond)  do { if (!(cond)) { DSCHED_BUG("dsched: " #cond); } } while (0)
/* Test build: a delete is about to claim a live victim. */
extern void dsched_check_delete_begun(const struct dsched_task *t) __attribute__((weak));
#define DSCHED_CHECK_DELETE_BEGUN(t)  do { if (dsched_check_delete_begun != NULL) { dsched_check_delete_begun(t); } } while (0)
#else
#define DSCHED_INVARIANT(cond)  ((void)0)
#define DSCHED_CHECK_DELETE_BEGUN(t)  ((void)0)
#endif

static inline dsched_core_t *dsched_core(unsigned c)   { return &dsched_g.core[c]; }
static inline unsigned dsched_this_core(void)          { return dsched_port_core_id(); }
/* A core number as the caller meant it, or the home of the role when it does not exist (C17). On one core: 0. */
#if DSCHED_NUM_CORES > 1
#define DSCHED_CORE_VALID(c)  ((c) >= 0 && (c) < (int)DSCHED_NUM_CORES)
#else
#define DSCHED_CORE_VALID(c)  ((c) == 0)
#endif

/* --- dsched.c: ready queues, wait lists, block and wake -------------------------------------- */

/* Ready queue of t->home. Ahead of the tasks of its level when `front` (a preempted task keeps its place),
 * behind them otherwise; an ordinary-class task goes where dsched_class_before() says. t is READY and
 * on_core 0. Does not notify. */
void dsched_rq_insert_locked(dsched_task_t *t, bool front);
void dsched_rq_remove_locked(dsched_task_t *t);

/* Wait lists: by level, highest first, equals oldest first. */
void dsched_waitq_init(dsched_waitq_t *wq);
void dsched_waitq_insert_locked(dsched_waitq_t *wq, dsched_task_t *t);
static inline bool dsched_waitq_empty(const dsched_waitq_t *wq)   { return dsched_list_empty(&wq->head); }
static inline dsched_task_t *dsched_waitq_first(const dsched_waitq_t *wq)
{
    return dsched_waitq_empty(wq) ? NULL : DSCHED_TASK_OF_LINK(wq->head.next);
}

/* The calling task blocks. t must be dsched_current(), READY. It becomes BLOCKED; with wq it joins that
 * list (kind DSCHED_WK_OBJ or _MUTEX), and with a deadline other than DSCHED_FOREVER its timeout is armed
 * on this core. A switch is requested. The caller unlocks (the switch happens at the restore) and
 * on its return takes the lock again to read t->wake. Never called in a handler or a critical section. */
void dsched_block_locked(dsched_task_t *t, dsched_waitq_t *wq, uint8_t kind, uint64_t deadline_us);

/* A BLOCKED task runs again with this reason. R6. false, and nothing done, when it is not BLOCKED (a
 * suspended or deleted task is not woken by an object). Returns through *outranks (optional) true when
 * the task now outranks the one running on the calling core. */
bool dsched_wake_locked(dsched_task_t *t, uint8_t reason, bool *outranks);

/* Takes a BLOCKED task out of its wait list and its timer queue and tells dsched_sync.c that a waiter
 * left (mutex lists only). Does not change its state. */
void dsched_unwait_locked(dsched_task_t *t);

/* base or inh of t changed: level = max(base, inh), and t sits in the right place again: its ready
 * queue, its wait list (and, for a mutex list, dsched_sync_level_changed_locked() follows the owner),
 * or its core's decision whether to switch. */
void dsched_setlevel_locked(dsched_task_t *t);

/* Starts, keeps or ends the slice of core c's running task: it runs one when the task is RR or ordinary
 * and the head of the ready queue has the same level. Called wherever the head or the current task
 * changed, and by dsched_timer_rearm_locked(). */
void dsched_slice_update_locked(unsigned c, uint64_t now);

/* Does core c have to switch now: its current task cannot continue (not READY), or the head of its queue
 * outranks it (a stolen task ranks as idle), or a slice ended. */
bool dsched_needs_switch_locked(unsigned c);
/* After a change to the queue or the current task of core c: this core, a request; another started core
 * that needs one (a switch, or a slice to arm), a directed interrupt. */
void dsched_notify_locked(unsigned c);

/* --- dsched_timer.c ------------------------------------------------------------------------- */

/* The calling core. Sorted by deadline, equals in order of insertion. Re-arms the one-shot if the head
 * changed. The entry must be IDLE. */
void dsched_tq_insert_locked(dsched_tq_t *e, uint64_t deadline_us);
/* The same for a caller that switches at once: the switch sets the one-shot. */
void dsched_tq_link_locked(dsched_tq_t *e, uint64_t deadline_us);
/* Any core's queue; nothing when IDLE. May leave the one-shot armed for a deadline that no longer exists:
 * it fires, finds nothing, and re-arms. */
void dsched_tq_remove_locked(dsched_tq_t *e);
/* This core: programs the one-shot for min(queue head, slice_end, dsched_class_next_event_locked()). */
void dsched_timer_rearm_locked(unsigned c);
/* The same with a clock just read. */
void dsched_timer_rearm_at_locked(unsigned c, uint64_t now);

/* --- dsched_class.c ----------- */

/* Fills t->base, level, policy, allowed, home, cls and flags from cfg, or -DSCHED_EINVAL: ORDINARY with a level
 * other than 1, a hard app level without a budget, a budget on a trusted level, an empty allowed set. A
 * core that does not exist, any role and DSCHED_CORE_ANY on one core all give home 0 and return 0 (AC16). */
int  dsched_class_task_init(dsched_task_t *t, const dsched_task_cfg_t *cfg);
/* Both are READY ordinary-class tasks: true when a goes ahead of b (smaller weighted time). */
bool dsched_class_before(const dsched_task_t *a, const dsched_task_t *b);
/* Charge `now - core.stamp_us` to t (or to the core's idle time), update weighted time and budget. May
 * demote t (changes base: dsched_setlevel_locked). */
void dsched_class_switch_out_locked(unsigned c, dsched_task_t *t, uint64_t now);
void dsched_class_switch_in_locked(unsigned c, dsched_task_t *t, uint64_t now);
/* t left a wait: credit clamp, window start. */
void dsched_class_wake_locked(dsched_task_t *t);
/* The next time the class needs this core's timer: end of the running task's budget or of its window;
 * UINT64_MAX when none. */
uint64_t dsched_class_next_event_locked(unsigned c, uint64_t now);
void dsched_class_enqueued_locked(dsched_task_t *t);
/* From dsched_on_timer(): enforce budgets of the running task, refill windows. Returns the task that
 * spent its budget (for hooks->budget_overrun, after the unlock) or NULL. */
dsched_task_t *dsched_class_tick_locked(unsigned c, uint64_t now);
/* t was just queued READY in its home queue. Decides who must be told (calls dsched_notify_locked()). */
void dsched_place_notify_locked(dsched_task_t *t);
#if DSCHED_NUM_CORES > 1
/* R9 */
void dsched_place_offer_locked(unsigned home);
uint8_t dsched_place_steal_level_locked(unsigned c);
/* Core c would run its idle task: a task marked ANY from another core's queue that c may run, removed
 * from that queue, or NULL. */
dsched_task_t *dsched_place_steal_locked(unsigned c);
/* true when dsched_place_steal_locked(c) would return a task. Reads only. */
bool dsched_place_stealable_locked(unsigned c);
#endif

/* --- dsched_sync.c ------------------------------------------- */

/* A waiter left the wait list `wq` of kind DSCHED_WK_MUTEX (by timeout, stop, wake): the owner's inherited
 * level is recomputed and the change followed along the chain. */
void dsched_sync_waiter_left_locked(dsched_task_t *t, dsched_waitq_t *wq);
/* A waiter of a mutex list changed level (t->wait_kind == DSCHED_WK_MUTEX): the owner inherits again. */
void dsched_sync_level_changed_locked(dsched_task_t *t);
/* t is deleted or ended while holding mutexes: they stay held (C2), their owner pointer is cleared and the
 * waiters keep waiting; t->held is emptied. */
void dsched_sync_task_gone_locked(dsched_task_t *t);
/* dsched_init: what the files keep in statics (an abandoned section leaves a count or a running timer behind). */
void dsched_sync_reset(void);
void dsched_service_reset(void);
/* Called by stop_locked() for any task about to become SUSPENDED (a task other than the caller: ready, running
 * on another core, or blocked), before its state changes. */
void dsched_sync_task_stopped_locked(dsched_task_t *t);

/* --- dsched_service.c ---------------------------------------- */

/* There is work for the service task (a timer fired, a task ended): wake it if it waits. */
void dsched_service_kick_locked(void);
/* From dsched_on_timer(): the timer `tm` expired. It is already out of the queue. A periodic timer is
 * armed again from the deadline (a missed period is skipped); the timer moves to dsched_g.fired and
 * its state to FIRED, and the service is kicked. */
void dsched_service_fire_locked(dsched_timer_t *tm, uint64_t now);

/* --- Unlocked reads ---------------------------------------------------------------------------- *
 * U1  core[c].cur, by core c with its interrupts off: only c writes it, in dsched_switch().
 * U2  task.name, stack_base, stack_size, user: written before the task is visible, or by the task itself.
 * U3  hooks: written once, by dsched_init().
 * U4  stats: aligned words, read by tests.
 * U6  the port's own calls and the lock.
 * U7  timer.cb: written once, before the timer is shared.
 * U8  core[c].fault: set by core c's fault handler, above the interrupt mask.
 */

/* --- Sizes (32-bit builds) ------------------------------------------------------------------- */
#if UINTPTR_MAX == 0xFFFFFFFFu
_Static_assert(sizeof(dsched_task_t) <= 112, "task block grew past the design");
_Static_assert(sizeof(dsched_sem_t) <= 16, "semaphore grew past the design");
_Static_assert(sizeof(dsched_mutex_t) <= 20, "mutex grew past the design");
_Static_assert(sizeof(dsched_queue_t) <= 28, "queue grew past the design");
_Static_assert(sizeof(dsched_timer_t) <= 32, "timer grew past the design");
#endif

#endif /* DUNEOS_DSCHED_INTERNAL_H */
