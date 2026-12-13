#pragma once

#include <stdbool.h>
#include <stdint.h>

/*
 * Captured-run state (ADR 016, EXIT-01): which task holds the one captured
 * run, whether it is inside the app body, where duneos_exit() unwinds to, and
 * the last exit code of each task that ran one.
 *
 * Pure: no ESP-IDF, no FreeRTOS, no lock. Tasks are opaque handles; the
 * caller serialises every call (supervisor.c holds a critical section), so
 * tests/host/test_captured_state.c compiles the shipped source.
 */

#define DUNEOS_CAPTURED_CODE_SLOTS 6

typedef struct {
    void    *task;
    int      code;
    unsigned seq;    /* when it was written; the oldest is evicted */
} duneos_captured_code_t;

typedef struct {
    void       *owner;       /* holds the run, acquire to release */
    void       *captured;    /* the owner, between enter and leave */
    const void *manifest;
    void       *checkpoint;  /* the owner's jmp_buf, between enter and leave */
    uint64_t    fd_base;     /* the owner's tracked fds at enter: they outlive the run */
    int         code;
    unsigned    seq;
    duneos_captured_code_t last[DUNEOS_CAPTURED_CODE_SLOTS];
} duneos_captured_state_t;

/*
 * 0 when `task` now holds the run. -EDEADLK when `task` already holds it (a
 * nested run), -EBUSY when another task does, -EINVAL for a NULL task.
 * -EPERM, with the state untouched, unless `slot_task`: the run is reaped only
 * when the supervisor deletes a slot task, so a thread that died holding it
 * would hold it forever (SUP-02).
 */
int duneos_captured_acquire(duneos_captured_state_t *s, void *task, bool slot_task);

/* Gives the run up. No effect unless `task` holds it. */
void duneos_captured_release(duneos_captured_state_t *s, void *task);

/*
 * Marks the run holder as inside the app body, with `checkpoint` as its
 * unwind target and an exit code of 0. -EPERM unless `task` holds the run.
 */
int duneos_captured_enter(duneos_captured_state_t *s, void *task,
                          const void *manifest, void *checkpoint);

/*
 * `fds` is the owner's tracked-fd mask (bit N = fd N) just before the app body.
 * Whatever it opens beyond those is the run's to close: duneos_captured_fd_leaked().
 * No effect unless `task` holds the run.
 */
void duneos_captured_fd_snapshot(duneos_captured_state_t *s, void *task, uint64_t fds);

/*
 * The bits of `fds` the run opened and did not close, for the caller to close
 * and untrack: tracked fds >= 3 that were not in the snapshot. 0 unless `task`
 * is inside the app body.
 */
uint64_t duneos_captured_fd_leaked(const duneos_captured_state_t *s,
                                   const void *task, uint64_t fds);

/* Calls `close_fn` on each fd >= 3 set in `fds` (what fd_leaked returned); the
 * number closed. The caller holds no lock: a close can block. */
int duneos_captured_fd_close(uint64_t fds, void (*close_fn)(int fd));

/* Ends the app body and records its exit code as `task`'s last one. */
void duneos_captured_leave(duneos_captured_state_t *s, void *task);

/* True only for the task between enter and leave. */
bool duneos_captured_is(const duneos_captured_state_t *s, const void *task);

/*
 * duneos_exit() on `task`: when it is captured, stores `code` and returns the
 * checkpoint to unwind to; otherwise NULL and the state is untouched.
 */
void *duneos_captured_exit(duneos_captured_state_t *s, void *task, int code);

/* `task`'s last recorded exit code, 0 when it has none. */
int duneos_captured_last_code(const duneos_captured_state_t *s, const void *task);

/*
 * `task` has been deleted: drops the run, the checkpoint and its exit code
 * if they were its own, so the next run from any task is accepted.
 */
void duneos_captured_reap(duneos_captured_state_t *s, void *task);
