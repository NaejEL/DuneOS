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
 * thread at creation and, at the app's exit, deletes each one registered for
 * that slot and generation before any pool is released.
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
} duneos_thread_reg_node_t;

typedef struct {
    duneos_thread_reg_node_t *head;
} duneos_thread_reg_t;

void duneos_thread_reg_add(duneos_thread_reg_t *r, duneos_thread_reg_node_t *n,
                           const void *slot, uint32_t gen);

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
