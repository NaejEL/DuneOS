#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "duneos/osal.h"
#include "duneos/vfs_fdtable.h"

/*
 * The native VFS wait queues for select() and poll() (ADR 062). Pure: OSAL
 * primitives only, no ESP-IDF. Nothing is allocated per wait: the waiter table
 * and one binary semaphore per waiter are made once, by duneos_vfs_wait_init.
 *
 * A wait runs begin, then the caller's own readiness check of every fd it
 * watches, then block when nothing was ready, then end. begin registers
 * before the check, so a backend notifying between the check and block is not
 * lost: its bits are already recorded when block starts.
 *
 * A backend calls duneos_vfs_wait_notify from a task, duneos_vfs_wait_notify_isr
 * from an interrupt (it never allocates and takes no lock a task holds across
 * a block). The supervisor calls duneos_vfs_wait_wake_task for a stop request
 * and duneos_vfs_wait_reap after it deletes a task.
 */

#define DUNEOS_VFS_WAIT_MAX 8

#define DUNEOS_VFS_WAIT_READ    0x1u
#define DUNEOS_VFS_WAIT_WRITE   0x2u
#define DUNEOS_VFS_WAIT_EXCEPT  0x4u
#define DUNEOS_VFS_WAIT_KINDS   3

/* One bit per fd, per kind: bit n of mask[k] is fd n for the kind 1u << k. */
typedef struct {
    uint64_t mask[DUNEOS_VFS_WAIT_KINDS];
} duneos_vfs_wait_set_t;

typedef struct {
    bool                  active;
    bool                  stop;
    const void           *owner;
    osal_sem_t            sem;
    duneos_vfs_wait_set_t watch;
    duneos_vfs_wait_set_t ready;
} duneos_vfs_waiter_t;

typedef struct {
    osal_spinlock_t     lock;
    duneos_vfs_waiter_t w[DUNEOS_VFS_WAIT_MAX];
} duneos_vfs_waitq_t;

/* -ENOMEM when a semaphore cannot be made. */
int  duneos_vfs_wait_init(duneos_vfs_waitq_t *q);
void duneos_vfs_wait_deinit(duneos_vfs_waitq_t *q);

/* Claims a waiter for `owner` watching `watch`. Returns its index, or
 * -ENOMEM when all DUNEOS_VFS_WAIT_MAX are held. */
int duneos_vfs_wait_begin(duneos_vfs_waitq_t *q, const void *owner,
                          const duneos_vfs_wait_set_t *watch);

/*
 * Waits for a notified fd, up to `timeout_ms` (0 polls, OSAL_WAIT_FOREVER
 * never gives up). Returns 1 with the ready bits in `ready`, 0 on timeout (not
 * before `timeout_ms` has passed), -EINTR when the owner was stop-woken (wake_task).
 * Bits notified since begin count, so a call made after a notify returns at once.
 */
int duneos_vfs_wait_block(duneos_vfs_waitq_t *q, int idx, uint32_t timeout_ms,
                          duneos_vfs_wait_set_t *ready);

/* Forgets the ready bits recorded so far. A waiter that re-checks readiness
 * after a wake-up calls it before the check, so a notify landing after the
 * check is kept and one the check already saw is not counted twice. */
void duneos_vfs_wait_rearm(duneos_vfs_waitq_t *q, int idx);

void duneos_vfs_wait_end(duneos_vfs_waitq_t *q, int idx);

/* `kinds` is an OR of DUNEOS_VFS_WAIT_*. Returns how many waiters it woke. */
int duneos_vfs_wait_notify(duneos_vfs_waitq_t *q, int fd, uint32_t kinds);
int duneos_vfs_wait_notify_isr(duneos_vfs_waitq_t *q, int fd, uint32_t kinds,
                               bool *higher_prio_task_woken);

/* The same for every fd whose bit is set in `fds`, under one lock hold. */
int duneos_vfs_wait_notify_mask(duneos_vfs_waitq_t *q, uint64_t fds, uint32_t kinds);
int duneos_vfs_wait_notify_mask_isr(duneos_vfs_waitq_t *q, uint64_t fds, uint32_t kinds,
                                    bool *higher_prio_task_woken);

/* Wakes every wait `owner` is in with -EINTR. Returns how many. */
int duneos_vfs_wait_wake_task(duneos_vfs_waitq_t *q, const void *owner);

/* Frees every waiter `owner` holds, for a task that was deleted inside a
 * wait; a freed waiter is never notified again. Returns how many. */
int duneos_vfs_wait_reap(duneos_vfs_waitq_t *q, const void *owner);

int duneos_vfs_wait_active(duneos_vfs_waitq_t *q);
