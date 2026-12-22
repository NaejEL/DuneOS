#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <pthread.h>
#include <stdint.h>

/*
 * MAIN-FIX-01 G1: the mutexes, rwlocks and condition variables an app made and
 * never destroyed.
 *
 * ESP-IDF allocates the object behind a `PTHREAD_MUTEX_INITIALIZER` (and the
 * rwlock and cond alike) from the kernel heap the first time it is locked, and
 * a static one is never destroyed by the app: a POSIX process gets it back when
 * it exits, an app here did not. The supervisor records each object an app
 * creates, by the handle the object's own storage holds, and at the app's exit
 * destroys what is still recorded for that slot and generation. The handle is
 * kept, not the address: the app's memory may be gone by then.
 *
 * Pure: the owner and the destroy are the caller's, so tests/host/test_lazy_sync.c
 * compiles the shipped source. Locking belongs to the caller.
 */

typedef enum {
    DUNEOS_LAZY_MUTEX,
    DUNEOS_LAZY_RWLOCK,
    DUNEOS_LAZY_COND,
} duneos_lazy_kind_t;

typedef struct duneos_lazy_node {
    struct duneos_lazy_node *next;
    const void        *slot;
    uint32_t           gen;
    duneos_lazy_kind_t kind;
    const void        *addr;    /* where the app holds the handle: the key of forget */
    uintptr_t          handle;
} duneos_lazy_node_t;

/* Bound of the records, so the scan `add` and `forget` make inside a critical section stays
 * short; an object made past it is not recorded and, never destroyed, stays lost (one warning per app). */
#define DUNEOS_LAZY_MAX 96

typedef struct {
    duneos_lazy_node_t *head;
    unsigned            count;
} duneos_lazy_reg_t;

typedef enum {
    DUNEOS_LAZY_REAP_DESTROY,
    DUNEOS_LAZY_REAP_LEAK,
} duneos_lazy_reap_action_t;

/* An object's internal lock (ESP-IDF's rwlock `resource_mutex`, cond `lock`) is taken with no
 * timeout by its destroy, and a thread deleted while holding it never releases it: after any
 * forced thread stop the records are dropped, not destroyed. */
duneos_lazy_reap_action_t duneos_lazy_reap_action(unsigned threads_stopped);

bool duneos_lazy_reg_full(const duneos_lazy_reg_t *r);

/* Full, and `addr` has no record to replace: only then is an add refused. */
bool duneos_lazy_reg_refuses(const duneos_lazy_reg_t *r, const void *addr);

/* Links `n`. A node already linked for `addr` (an object initialised again) is
 * returned unlinked instead and must be freed by the caller; NULL otherwise. */
duneos_lazy_node_t *duneos_lazy_reg_add(duneos_lazy_reg_t *r, duneos_lazy_node_t *n);

/* Unlinks and returns the node of `addr`, NULL when none. */
duneos_lazy_node_t *duneos_lazy_reg_forget(duneos_lazy_reg_t *r, const void *addr);

/* Unlinks and returns the next node of (slot, gen), NULL when none is left. */
duneos_lazy_node_t *duneos_lazy_reg_take(duneos_lazy_reg_t *r, const void *slot, uint32_t gen);

/*
 * Kernel side (symbols.c, supervisor.c), not pure: the destroy of an object by its
 * handle, 0 when it was freed (EBUSY when a thread still holds it, which stays
 * lost); and the calling app's record of an object it made or no longer has.
 */
int  duneos_lazy_sync_destroy(duneos_lazy_kind_t kind, uintptr_t handle);
void duneos_supervisor_lazy_note(duneos_lazy_kind_t kind, const void *addr, uintptr_t handle);
void duneos_supervisor_lazy_forget(const void *addr);

/* The app-facing mutex calls that record what they create; the export row and the API table
 * (libdune's pthread_mutex_*) both point at them. */
int duneos_pthread_mutex_init(pthread_mutex_t *m, const pthread_mutexattr_t *attr);
int duneos_pthread_mutex_destroy(pthread_mutex_t *m);
int duneos_pthread_mutex_lock(pthread_mutex_t *m);
int duneos_pthread_mutex_trylock(pthread_mutex_t *m);
