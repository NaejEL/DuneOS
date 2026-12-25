#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/*
 * POSIX-07: the threads an app created and has not yet seen end.
 *
 * A thread outlives the app task that made it unless something stops it, and
 * the app's code, data and heap pools are freed when that task exits: a thread
 * left running (a worker that loops until told to stop, a joinable thread
 * nobody joined) then executes freed memory. The supervisor registers every
 * thread at creation and, at the app's exit, asks each one registered for that
 * slot and generation to leave, and deletes only those that reach no safe point
 * within DUNEOS_THREAD_EXIT_WAIT_MS, before any pool is released.
 *
 * Pure: no ESP-IDF, no FreeRTOS, so tests/host/test_thread_reg.c compiles the
 * shipped source. Locking belongs to the caller.
 */

typedef struct duneos_thread_reg_node {
    struct duneos_thread_reg_node *next;
    const void *slot;
    uint32_t    gen;
    void       *task;     /* NULL until the thread has started and recorded itself */
    bool        reaping;  /* handed out by _next_victim, its deletion is under way */
    bool        exit_req; /* the app is ending: the thread leaves at its next safe point */
    bool        leaving;  /* the thread is inside its own exit: _next_victim waits for it */
    uint32_t    depth;    /* kernel sections the thread is inside: never a victim meanwhile */
    uint32_t    activity; /* its own section entries and exits so far: the reap's progress mark */
} duneos_thread_reg_node_t;

typedef struct {
    duneos_thread_reg_node_t *head;
} duneos_thread_reg_t;

/* Section entries and exits so far of the threads of (slot, gen) alone: another
 * app's busy thread never moves it. */
/* A completed SD command or flash operation under the thread's section: the same mark as a
 * section entry or exit, so the reap's bound counts it as progress. False when `task` is
 * not a registered thread. */
bool duneos_thread_reg_progress(duneos_thread_reg_t *r, const void *task);
uint32_t duneos_thread_reg_activity(const duneos_thread_reg_t *r, const void *slot, uint32_t gen);

void duneos_thread_reg_add(duneos_thread_reg_t *r, duneos_thread_reg_node_t *n,
                           const void *slot, uint32_t gen);

/*
 * Asks every thread of (slot, gen) to leave through its own exit path, which
 * returns what ESP-IDF's pthread layer holds for it (a deleted task never does).
 * Returns how many were asked. A thread that never reaches a safe point is
 * still deleted by _next_victim afterwards.
 */
unsigned duneos_thread_reg_request_exit(duneos_thread_reg_t *r, const void *slot, uint32_t gen);

/* Threads of (slot, gen) still registered: those that left have unlinked themselves. */
unsigned duneos_thread_reg_count(const duneos_thread_reg_t *r, const void *slot, uint32_t gen);

/*
 * A section entry (delta > 0) or exit (delta < 0) of the thread whose task is
 * `task`, under the caller's lock, the one _next_victim runs under: the check
 * and the delete are one step. False when no registered thread has that task.
 * A thread inside a section is not handed out; it becomes a victim, or leaves by
 * itself, once the section closes.
 */
bool duneos_thread_reg_section(duneos_thread_reg_t *r, const void *task, int delta);

/* Sections the thread whose task is `task` is inside; 0 for an unknown task. */
uint32_t duneos_thread_reg_depth(const duneos_thread_reg_t *r, const void *task);

/* Threads of (slot, gen) currently inside a section. */
unsigned duneos_thread_reg_in_section(const duneos_thread_reg_t *r, const void *slot, uint32_t gen);

/* Unlinks `n`; true when it was registered. Safe on a node already removed. */
bool duneos_thread_reg_remove(duneos_thread_reg_t *r, duneos_thread_reg_node_t *n);

/*
 * The next thread of (slot, gen) to delete: one that has recorded its task and
 * is not already being reaped, which is marked reaping. NULL when none can be
 * taken now; *pending counts the ones of that instance still unaccounted for
 * (not yet started, or already handed out and not yet gone).
 */
duneos_thread_reg_node_t *duneos_thread_reg_next_victim(duneos_thread_reg_t *r,
                                                        const void *slot, uint32_t gen,
                                                        unsigned *pending);

/*
 * A victim is handed out (reaping), stopped by the caller outside the lock (OSAL
 * clause C20, which a critical section forbids) and only then deleted. Between the
 * hand-out and the stop the thread keeps running, so two things can still happen
 * under the caller's lock, and each is closed here:
 *
 * - _commit_victim, called once the thread is stopped: false when it entered a
 *   section meanwhile. The claim is dropped, and the caller resumes the thread; it
 *   is a victim again once the section closes.
 * - _begin_leave and _may_unlink, asked by the thread itself on its own exit path:
 *   a claimed thread must not start leaving (it would stop holding the pthread
 *   layer's list lock) nor unlink its node (the delete then frees a record the
 *   caller still reads). It waits, and the caller stops it, or drops the claim.
 *   A thread deleted by force unlinks from outside its own context and is not
 *   asked.
 * - A refused _may_unlink marks the node leaving: ESP-IDF has already taken the
 *   thread's key off its list before it calls the destructor, so a delete from here
 *   would never run it and the node would stay linked for good. _commit_victim then
 *   refuses the node and drops the claim; the caller resumes the thread, which
 *   unlinks itself, and _next_victim counts it as pending until it has.
 */
bool duneos_thread_reg_commit_victim(duneos_thread_reg_node_t *n);
/*
 * After the caller deleted the victim `task` of (slot, gen): the node of that task if it is
 * still linked and still claimed, NULL when the delete ran the thread's own destructor and
 * so unlinked it. The thread can be deleted in the instant between ESP-IDF taking its key
 * off the list and the destructor reaching the registry, which no check made before the
 * delete can see; the caller unlinks and frees what it finds. Compares the handle, never
 * dereferences a node the caller no longer owns.
 */
duneos_thread_reg_node_t *duneos_thread_reg_stranded(duneos_thread_reg_t *r, const void *slot,
                                                     uint32_t gen, const void *task);
bool duneos_thread_reg_begin_leave(duneos_thread_reg_node_t *n);
bool duneos_thread_reg_may_unlink(duneos_thread_reg_node_t *n);
