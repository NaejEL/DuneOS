/*
 * dsched_internal.h — what the files of lib/sched share (ADR 086, SPEC-SCHED-01).
 *
 * Not a public header: only the files below include it. It is the contract between the four
 * builders of the steps, so a change here is one separate commit, announced.
 *
 *   dsched.c          S1  state, lock use, ready queues, choice of the next task, task lifecycle,
 *                         block and wake, wait lists, dsched_switch(), dsched_on_ipi(), idle
 *   dsched_timer.c    S1  per-core timer queue, timeouts, next event, dsched_on_timer(), dsched_now_us()
 *   dsched_class.c    S3  classes, budgets, weights, placement, stealing, accounting
 *   dsched_sync.c     S2  semaphore, mutex (inheritance), queue, event group
 *   dsched_service.c  S2  software timers, the timer-service task, the reaper loop
 *
 * ---- The lock --------------------------------------------------------------------------------
 *
 * One scheduler lock, taken with this core's interrupts off. With DSCHED_NUM_CORES 1 "the lock" is the
 * interrupt mask alone and no port lock call exists in the object.
 *
 * R1  Every field of every object is read and written with the lock held, except the lines of
 *     "Atomics and unlocked reads" at the end. A function whose name ends in _locked is called
 *     with the lock held and returns with it held; no other function of this header is.
 * R2  A _locked function never takes the lock and never calls a function that does. The only port
 *     functions it may call are dsched_port_now_us(), _timer_arm(), _ipi(), _switch_request(),
 *     _core_id(), _in_irq() and _panic().
 * R3  The core calls nothing outside lib/sched with the lock held. Hooks (dsched_hooks_t), timer
 *     callbacks and a task's entry run after the unlock. dsched_port_ctx_init() writes only the
 *     stack of a task nobody can see yet, and runs before the lock is taken.
 * R4  Lock order: the caller's own locks (osal_spinlock_t, a critical section) first, the scheduler
 *     lock last. The core takes no other lock. A wake made inside a critical section requests a
 *     switch that waits for the outermost exit: interrupts stay masked until then.
 * R5  A call that wakes several waiters or expires several timers does one wake, then
 *     dsched_relock(), then looks at the head of the list again. It keeps no pointer to a waiter
 *     across a relock: another core may delete, suspend or time out that waiter in between.
 *     The interrupts of the caller come back on at each relock, so a long burst delays no interrupt,
 *     EXCEPT where the caller is already masked (dsched_on_timer is entered masked: a burst of expiries is
 *     one interrupts-off stretch, each expiry one lock hold) and in dsched_evgrp_set and the waits of delete
 *     and suspend, which keep this core's interrupts off on purpose (below) and open only the lock: they hold
 *     it for DSCHED_EVGRP_WAKES wakes, or a spin step, at a time.
 * R6  A wake does these four things in this order, all in one locked section: take the task out of
 *     its wait list and timer queue; set its state and the reason; put it in its home queue, unless
 *     it is still current on a core (on_core != 0), in which case only the state changes; tell the
 *     core that must switch (dsched_notify_locked: a request for this core, a directed interrupt
 *     for another). The notice comes last, so the target always finds the task queued.
 * R7  A timer or a timeout is armed on the calling core only. A core's one-shot is programmed by that
 *     core alone, from dsched_timer_rearm_locked(), and is never later than the next event. A
 *     change to another core's queue head that needs a new deadline is a directed interrupt, and
 *     the target re-arms in dsched_on_ipi().
 * R8  Unlock before interrupts come back on (dsched_unlock() restores the state after the lock),
 *     because the switch, the timer and the directed interrupt all take the lock.
 *
 * ---- The task state machine -----------------------------------------------------------------
 *
 * Four files change a task: its life (created, blocked, handed a result, stopped, deleted, ending itself, reaped),
 * its level (base, inherited, demoted, window) and its place (ready queue, wait list, timer queue, core). Each
 * change has ONE function that makes it, with the lock held; the others call it. A task is in exactly one of the
 * places below, and the columns are what must be true there (R1: all of it read and written under the lock).
 *
 *   place    state      on_core   link is in            tq (timeout)      wait, wait_kind
 *   -------- ---------- --------- --------------------- ----------------- ------------------------------------
 *   queued   READY      0         rq[home]              idle              NULL; or the object that handed it a
 *                                                                         result, with DSCHED_WK_HANDED (below)
 *   current  READY      core + 1  nothing               idle              as queued
 *   waiting  BLOCKED    0 or c+1  the wait list `wait`  armed if timed     the object and its kind; a sleep: NULL
 *   stopped  SUSPENDED  0 or c+1  nothing               idle              NULL
 *   ended    ZOMBIE     0 or c+1  `zombies`, or nothing idle              NULL
 *   free     FREE       0         nothing               idle              NULL
 *
 * "or c+1": a task that has been blocked, stopped or ended is still current on its core until that core takes
 * its switch (I2); until then it is where its state says, and a core that finds it with a state other than READY
 * leaves it where it is. A ZOMBIE is in `zombies` when it ended itself (the reaper frees it) and in no list when
 * dsched_task_delete() claimed it (the deleter frees it): nobody else ever frees a block.
 *
 * Transitions. `by` is the one function that makes it; every other path goes through it.
 *
 *   transition                         by                            what it does besides the state
 *   ---------------------------------- ----------------------------- -------------------------------------------
 *   (new) -> queued                    dsched_task_init              clamp of credit (place_notify), notify home
 *   queued -> current                  dsched_switch                 on_core, class switch-in, offer (R9)
 *   current -> queued                  dsched_switch                 behind or ahead of its equals, notify home
 *   current -> waiting                 dsched_block_locked           into the wait list and timer queue
 *   waiting -> queued | current        dsched_wake_locked            out of both, then make_ready_locked
 *   stopped -> queued | current        dsched_task_resume            make_ready_locked, the same one
 *   queued | waiting | current -> stopped
 *                                      stop_locked (another task),   out of the queue or list FIRST, then the state,
 *                                      suspend_self (itself)         then the give-back of a handed result
 *   current -> ended (itself)          dsched_task_exit              zombies; held mutexes stay held (C2)
 *   any live -> ended (claimed)        dsched_task_delete            stop_locked, then ZOMBIE in no list; after the
 *                                                                    core has switched, gone + FREE (below)
 *   ended (listed) -> free             dsched_reap_one               unlinks, FREE, then the task_dead hook
 *   level changes                      dsched_setlevel_locked        re-sorts where the task is (see L1-L3)
 *
 * make_ready_locked() is the only way a task that was off the queues comes back, for a wake and for a resume: the
 * window of a hard task and the credit of an ordinary one (class wake) are settled there, then the task is
 * queued, or, when it is still current, only its state changes (R6).
 *
 * Handed results. A waker that satisfies a waiter does it for the waiter: it takes the semaphore's token, the
 * mutex's ownership or the event group's bits for it, under the lock, takes it out of the wait list and wakes it
 * (dsched_sync.c). The task keeps `wait` and DSCHED_WK_HANDED until it runs and takes the result in park_locked().
 * Why not let the waiter claim it when it runs, as FreeRTOS does: a task that arrives between the wake and the
 * run could take what was given (the woken waiter then sleeps again, and loses its place), a mutex would have no
 * owner while its waiters are ready, which breaks inheritance and the order of ownership that the conformance
 * suite pins, and a stopped or deleted woken waiter would still need its wake passed on to the next one, which is
 * the same give-back under another name. What the choice costs: stop_locked() and delete must give the result
 * back, and an object must not be destroyed while a task it handed a result to may still be stopped or deleted.
 * A stop gives the result back (revoke_locked) AFTER the task is out of the queue and SUSPENDED; the mutex or
 * the token goes to the next waiter or is free (owner NULL, depth 0, count + 1).
 *
 * Levels. L1: level == max(base, inh). L2: a level is changed only by dsched_setlevel_locked(), or written
 * directly where the task is in no queue and no wait list (promote_direct for a task that is current or being
 * woken; dsched_sync_task_gone_locked for a claimed or ended one): a transition that takes a task out of a queue
 * sets its state before it can change that task's level. L3: setlevel puts the task where it belongs: its wait
 * list (and the owner it waits for), its core's decision when current, its ready queue when READY and off cores.
 *
 * Deletion. dsched_task_delete() stops the victim and makes it ZOMBIE in the same locked section, the claim.
 * From then: a resume does nothing (it needs SUSPENDED), a second delete or a suspend says -EINVAL, a block
 * or a suspend made by the victim itself while it finishes its last locked section only asks for its switch,
 * its own task_exit leaves it out of `zombies`, the reaper never sees it. The deleter waits, with this core's
 * interrupts off and the lock open to the others, until the victim's core has switched (the core's `epoch`
 * changed or `cur` is another task: pointers compared; the victim is read only while it is that core's current
 * task, so it cannot have been reaped), or the victim was resumed (a suspend only), then gives back what the
 * victim holds (dsched_sync_task_gone_locked) and sets FREE. It reads its own victim after the wait because
 * nobody else can free it. The interrupts stay off so that a task deleted while it deletes is not switched
 * away in the middle: its victim would be claimed by nobody. The one that claimed first finishes; the other
 * is claimed, and its own delete or suspend, which starts with dsched_gate_locked(), parks it for good.
 *
 * The gate. A claimed or stopped task keeps running on its core until the core takes the interrupt. Every task
 * call that takes something (token, mutex, item, event bits), and every delete and suspend, begins its locked
 * section with dsched_gate_locked() and repeats it after each wait: a task whose state is not READY asks for its
 * switch and relocks until it runs again, so it takes nothing it was just made to give back.
 *
 * A caller that is already masked (a non-blocking take, receive or trylock inside a critical section) cannot be
 * switched away: the gate sees that its core's epoch did not change across the relock and returns false after
 * that one relock. The call then takes nothing and answers as if the object had nothing for it (sem_take and
 * queue_receive and evgrp_wait -ETIMEDOUT, a trylock -EBUSY; delete and suspend -EBUSY, which C9 forbids in a
 * critical section anyway), and the stop it was caught by is taken when the section ends: the request for the
 * switch is already made, and the core that stopped the task has been waiting for that switch all the time.
 * Before this the gate waited for a switch that the mask forbids while the stopper waited masked for it:
 * both cores were dead for good.
 *
 * ---- Masked waits against calls allowed in a critical section or an interrupt ---------------------
 *
 * A wait that keeps its core's interrupts off ends only when another core does something, and that other core
 * may be inside a critical section or a handler of its own. Every such wait, and what could hold it for ever:
 *
 *   wait                        waits for                             what could block it, and why nothing does
 *   --------------------------- ------------------------------------- ----------------------------------------
 *   delete / suspend: the stop  the victim's core to take its switch  a masked section of that core, which is
 *   (wait_off_core_locked)      (its epoch to change); lock open      finite unless it waits for THIS core: only
 *                                                                     another delete or suspend does (C9: not
 *                                                                     in a critical section), and the gate stops
 *                                                                     a claimed or stopped caller before it
 *                                                                     starts one; claims are ordered in time,
 *                                                                     so no cycle of such waits exists
 *   the gate                    nothing: a masked caller returns      -
 *   evgrp_set / evgrp_deinit    the lock, between batches             the lock is fair (dsched_port.h) and no
 *   (batches)                                                         hold waits for anything
 *   reap_one: a busy slot       a hook of another reaper to return    the hooks do not call the core's masked
 *                                                                     waits; the wait is made with interrupts on
 *   every call: the lock        the holder to leave                   holds are bounded (2,400 estimated cycles,
 *                                                                     figures.py) and wait for nothing
 *
 * Against these, every call that dsched.h allows in a critical section or an interrupt ("any"): sem_give,
 * mutex trylock and the takes with a zero timeout, queue_send and queue_receive with a zero timeout,
 * evgrp_set / clear / get / deinit, evgrp_wait with a zero timeout, task_resume, timer_start and timer_stop,
 * the readings. None of them waits for another core, except evgrp_set and evgrp_deinit between their batches
 * (the lock only), and the three non-blocking takes at the gate, which now return. A masked evgrp_set keeps
 * its own core masked for the whole call, which project/sched-figures.md gives for 32 waiters.
 *
 * ---- After a relock: what may have appeared -----------------------------------------------------
 *
 * dsched_relock() opens the lock and the interrupts of this core: every other core, and this core's own
 * handlers, run. A function that relocks keeps only what no other call can change, and looks again at
 * everything else. For a task `t` other than the caller, at each relock site:
 *
 *   site                      what the code keeps                   what may have happened meanwhile
 *   ------------------------- ------------------------------------- ----------------------------------------
 *   task_suspend (stop wait)  the core c, its `cur` and `epoch`     t ended itself, was reaped or deleted,
 *                                                                   was resumed: t is read only while it is
 *                                                                   c's current task; the wait keeps this core's
 *                                                                   interrupts off (no relock)
 *   task_delete (stop wait)   the same, and the claim (ZOMBIE)      nothing can free or resume t
 *   a task's own call after   its state READY                       it was stopped or claimed: the gate parks it
 *   a wait or at its start                                          before it takes anything
 *   evgrp_set (batches)       the waiters on its own stack list     a waiter timed out, was stopped or deleted
 *                                                                   by another core: it left the list as from
 *                                                                   any wait list. The group is not read
 *   on_timer (expiry loop)    nothing of the task just woken        it was stopped, deleted, or ran and blocked
 *                                                                   again; the queue head is another entry
 *   multi-wake in sync        nothing of a waiter                   the next waiter left (timeout, stop, delete)
 *   evgrp / sem / queue /     nothing of the object after a relock  the object may have been destroyed by the
 *   mutex after a wake                                              woken task
 *
 * A task's own state after a relock is never assumed either: it can be SUSPENDED by a stop, or ZOMBIE when
 * a delete claimed it, while its interrupts were on (dsched_block_locked() accepts both and asks for the
 * switch that takes it off the core).
 *
 * ---- Where a task is -------------------------------------------------------------------------
 *
 * I1  A task is in exactly one place of the table above. Current on a core (on_core != 0) it is in no
 *     ready queue, whatever its state.
 * I2  On_core is set by dsched_switch() when it returns the task and cleared by the next
 *     dsched_switch() on that core, once the saved context is stored. Between the two the task is
 *     "current", and a wake, a suspend or a delete aimed at it changes its state and nothing else:
 *     the switch of that core then requeues it (READY) or lets it go. Every switch of a core adds one
 *     to its `epoch`.
 * I3  Every queue is ordered: ready queues and wait lists by level, highest first, equals by arrival
 *     (ordinary-class tasks of a ready queue by dsched_class_before()); a timer queue by deadline.
 * I4  level == max(base, inh). inh is the highest level of the waiters of the mutexes the task holds,
 *     and is recomputed at each unlock and each time a waiter leaves (dsched_sync.c).
 * I5  A core's one-shot is armed for the earliest of: the head of its timer queue, the end of its
 *     slice, dsched_class_next_event_locked(). Or earlier.
 * I6  A started core runs a task of the highest level among those that must run there: the head of
 *     its ready queue does not outrank its current task, unless a switch or a directed interrupt is
 *     on its way. An idle core never waits while its queue or a task it may steal is ready.
 * R9  What keeps I6 for the "any" tasks: every change of a core's queue or current task ends in
 *     dsched_notify_locked() or dsched_switch(), and both call dsched_place_offer_locked(): every idle core that may
 *     take the first "any" task of that queue is told, unless the queue's own core is about to take it. A
 *     decision "the home core will take it" is therefore taken again at every change that could undo it. The offer
 *     walks the queue up to the first "any" task, so its cost is the length of the ready queue, and only when
 *     some other core is idle. A core that steals the first "any" task of another core's queue offers that queue
 *     again, for the next one (dsched_switch()).
 *

 * ---- Who calls what -------------------------------------------------------------------------
 *
 *   public task call (sem_take, sleep, delete ...) -> dsched_lock() -> _locked helpers -> dsched_unlock()
 *   dsched_on_timer()   (handler)  dsched_lock(); expire entries, one per locked section (R5);
 *                       dsched_class_tick_locked(); dsched_timer_rearm_locked(); dsched_unlock();
 *                       then the budget hook. A timer entry goes to dsched_service_fire_locked().
 *   dsched_on_ipi()     (handler)  dsched_lock(); a switch if dsched_needs_switch_locked(); re-arm; unlock
 *   dsched_switch()     (switch handler) see "The switch" below
 *   dsched_block_locked / dsched_wake_locked / dsched_unwait_locked / dsched_setlevel_locked
 *                       -> dsched_tq_*_locked, dsched_class_*_locked, dsched_place_*_locked,
 *                          dsched_sync_*_locked (hooks the sync file gives the core), dsched_notify_locked
 *   dsched_class.c      calls dsched_setlevel_locked() (a demotion), dsched_notify_locked(), the
 *                       queue helpers; reads cores and tasks; never touches a list head directly
 *   dsched_sync.c       calls dsched_block_locked(), dsched_wake_locked(), dsched_setlevel_locked(),
 *                       dsched_waitq_*; owns `inh`, `held`, `wait_arg`, `wait_kind`
 *   dsched_service.c    calls dsched_tq_*_locked, dsched_block_locked(), dsched_wake_locked(), dsched_reap_one()
 *
 * ---- The switch (Q1 a) ----------------------------------------------------------------------
 *
 * dsched_switch(saved), interrupts off, in the port's handler, off the outgoing task's stack:
 *   lock; t = core.cur; if t: t->sp = saved; dsched_class_switch_out_locked(); check the guard words
 *   (a damaged one is reported after the unlock); t->on_core = 0; core.cur = NULL; READY: requeue,
 *   behind its equals when DSCHED_TF_TAIL is set, ahead of them otherwise (it keeps its place), then
 *   dsched_place_notify_locked(); ZOMBIE and others: left where they are. Pick: the head of the ready
 *   queue; the idle task when nothing else; a task stolen from another core's queue when the head is
 *   the idle task (dsched_place_steal_locked, N > 1); remove it, core.cur = it, on_core = core + 1,
 *   dsched_class_switch_in_locked(); re-arm; unlock; return its sp.
 * The idle task of a core is a task of level 0 that is always READY: it sits at the tail of its queue
 * when not running, so the queue is never empty.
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

/* Release the lock only, interrupts stay masked: the idle loop tests for work under the lock, then waits
 * with interrupts off and no window in between. Pair with dsched_lock() and dsched_port_irq_restore(). */
static inline void dsched_unlock_keep_irq(void)
{
#if DSCHED_NUM_CORES > 1
    dsched_port_unlock();
#endif
}

/* Called with the lock held at the top of every task call that takes something (a token, a mutex, an item,
 * event bits) and again after each wait: a task that a stop or a delete has already claimed, whose core has not
 * yet taken the switch, goes off its core here and takes nothing. Returns when the task is READY. */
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
/* Optional, test build: dsched_task_delete() has found its victim alive and is about to claim it. A schedule in
 * which the victim had ended and been reaped before the call is a call on a dead handle, which no rule covers. */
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
/* Any core's queue; nothing when IDLE. May leave the one-shot armed for a deadline that no longer exists:
 * it fires, finds nothing, and re-arms. */
void dsched_tq_remove_locked(dsched_tq_t *e);
/* This core: programs the one-shot for min(queue head, slice_end, dsched_class_next_event_locked()). */
void dsched_timer_rearm_locked(unsigned c);

/* --- dsched_class.c (S3). S1 supplies a stub: FIFO and RR by level, no budgets, no stealing -- */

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
void dsched_class_wake_locked(dsched_task_t *t, uint64_t now);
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
/* Core `home`'s queue or current task changed: every idle core that may take the first "any" task of the queue
 * is told, unless `home` itself is about to take it. Called by dsched_notify_locked() and at the end of every
 * switch, so a change that takes away what a core was going to do (a higher task queued ahead, the current
 * task's level raised, the choice made) offers the task again. Nothing for a queue with no idle core around. */
void dsched_place_offer_locked(unsigned home);
uint8_t dsched_place_steal_level_locked(unsigned c);
/* Core c would run its idle task: a task marked ANY from another core's queue that c may run, removed
 * from that queue, or NULL. */
dsched_task_t *dsched_place_steal_locked(unsigned c);
/* true when dsched_place_steal_locked(c) would return a task. Reads only. */
bool dsched_place_stealable_locked(unsigned c);
#endif

/* --- dsched_sync.c (S2). S1 supplies empty stubs ------------------------------------------- */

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

/* --- dsched_service.c (S2). S1 supplies empty stubs ---------------------------------------- */

/* There is work for the service task (a timer fired, a task ended): wake it if it waits. */
void dsched_service_kick_locked(void);
/* From dsched_on_timer(): the timer `tm` expired. It is already out of the queue. A periodic timer is
 * armed again from the deadline (a missed period is skipped); the timer moves to dsched_g.fired and
 * its state to FIRED, and the service is kicked. */
void dsched_service_fire_locked(dsched_timer_t *tm, uint64_t now);

/* --- Atomics and unlocked reads -------------------------------------------------------------- *
 * The instrumented build reports a read or write of scheduler state made without the lock, except these.
 * Each line says why it is safe. There is no atomic instruction in lib/sched: a new line here, with
 * its reason, is the only way to add one.
 *
 * U1  dsched_g.core[c].cur read by core c with its interrupts off and no lock (dsched_current(),
 *     dsched_this_core()'s callers): only core c writes it, and only inside dsched_switch(), which
 *     does not run while its own interrupts are off.
 * U2  task.name, stack_base, stack_size, user: written by dsched_task_init() before the task is
 *     visible; user is the OSAL backend's own word, written by the task itself.
 * U3  dsched_g.hooks: written by dsched_init() and never again.
 * U4  dsched_g.stats counters: incremented under the lock; read unlocked by tests: a torn read is not
 *     possible on an aligned 32-bit word.
 * U8  dsched_g.core[c].fault: set by dsched_stack_fault() from core c's own fault handler, above the interrupt
 *     mask, where no lock may be taken; read and cleared by core c in dsched_switch() under the lock. Only
 *     core c writes it outside the lock, one byte, and the handler returns into the switch on the same core.
 * U7  timer.cb: written once by dsched_timer_init() before the timer is shared and read by
 *     dsched_timer_start() to refuse an uninitialised timer; re-initialising a timer that is in use
 *     is a caller error, as for any object.
 * U6  the port's own calls (dsched_port_*) and the lock itself.
 */

/* --- Sizes (32-bit builds) ------------------------------------------------------------------- *
 * The design: task 112 B, semaphore 16, mutex 20, queue 28, timer 32. Pinned here; a change is a
 * decision, and figures in project/sched-figures.md follow. */
#if UINTPTR_MAX == 0xFFFFFFFFu
_Static_assert(sizeof(dsched_task_t) <= 112, "task block grew past the design");
_Static_assert(sizeof(dsched_sem_t) <= 16, "semaphore grew past the design");
_Static_assert(sizeof(dsched_mutex_t) <= 20, "mutex grew past the design");
_Static_assert(sizeof(dsched_queue_t) <= 28, "queue grew past the design");
_Static_assert(sizeof(dsched_timer_t) <= 32, "timer grew past the design");
#endif

#endif /* DUNEOS_DSCHED_INTERNAL_H */
