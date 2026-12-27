/*
 * lock.c — the C library's locks, which ESP-IDF's code borrows too (sys/lock.h), on the OSAL's mutexes. A lock holds
 * the handle of its mutex; one nobody initialised is made at its first use. Before the first task there is nothing to
 * wait for and no lock is taken. An interrupt takes a lock at once or not at all.
 */
#include <stdbool.h>
#include <stdlib.h>
#include <sys/lock.h>

#include "duneos/osal.h"

/* PicoLibc's one lock of its own, recursive. Only its address counts: the mutex is s_library's. */
extern char duneos_libc_lock_tag __asm__("__lock___libc_recursive_mutex");
char        duneos_libc_lock_tag;
static _lock_t s_library;

static _lock_t make(bool recursive)
{
    void *m = recursive ? (void *)osal_rmutex_create() : (void *)osal_mutex_create();
    if (!m) abort();
    return (_lock_t)m;
}

static void destroy(_lock_t l, bool recursive)
{
    if (recursive) osal_rmutex_destroy((osal_rmutex_t)l);
    else osal_mutex_destroy((osal_mutex_t)l);
}

static _lock_t handle(_lock_t *lock, bool recursive)
{
    _lock_t l = __atomic_load_n(lock, __ATOMIC_ACQUIRE);
    if (l) return l;
    _lock_t mine = make(recursive), seen = NULL;
    if (__atomic_compare_exchange_n(lock, &seen, mine, false, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) return mine;
    destroy(mine, recursive);       /* the other core was first */
    return seen;
}

static bool before_tasks(void)
{
    return osal_task_current() == NULL;
}

/* 0, or -1 when `wait` is false and another task has it. */
static int take(_lock_t *lock, bool recursive, bool wait)
{
    if (before_tasks()) return 0;
    const bool isr = osal_in_isr();
    if (isr && recursive) abort();  /* an interrupt is no owner that could come back for a second one */
    _lock_t l = handle(lock, recursive);
    if (wait && !isr) {
        if (recursive) osal_rmutex_lock((osal_rmutex_t)l, OSAL_WAIT_FOREVER);
        else osal_mutex_lock((osal_mutex_t)l);
        return 0;
    }
    int r = recursive ? osal_rmutex_lock((osal_rmutex_t)l, 0) : osal_mutex_trylock((osal_mutex_t)l);
    if (r != 0 && wait) abort();
    return r == 0 ? 0 : -1;
}

static void give(_lock_t *lock, bool recursive)
{
    if (before_tasks() || !*lock) return;   /* taken before the first task: there was no mutex */
    if (recursive) osal_rmutex_unlock((osal_rmutex_t)*lock);
    else osal_mutex_unlock((osal_mutex_t)*lock);
}

static void end(_lock_t *lock, bool recursive)
{
    if (*lock) destroy(*lock, recursive);
    *lock = NULL;
}

/* ----- sys/lock.h of ESP-IDF: by address ----- */

void _lock_init(_lock_t *l)                  { *l = make(false); }
void _lock_init_recursive(_lock_t *l)        { *l = make(true); }
void _lock_close(_lock_t *l)                 { end(l, false); }
void _lock_close_recursive(_lock_t *l)       { end(l, true); }
void _lock_acquire(_lock_t *l)               { take(l, false, true); }
void _lock_acquire_recursive(_lock_t *l)     { take(l, true, true); }
int  _lock_try_acquire(_lock_t *l)           { return take(l, false, false); }
int  _lock_try_acquire_recursive(_lock_t *l) { return take(l, true, false); }
void _lock_release(_lock_t *l)               { give(l, false); }
void _lock_release_recursive(_lock_t *l)     { give(l, true); }

/* ----- PicoLibc's: by value, and its own lock by its address ----- */

static _lock_t *own(_LOCK_T *l)
{
    return (void *)*l == (void *)&duneos_libc_lock_tag ? &s_library : l;
}

void __retarget_lock_init(_LOCK_T *l)                 { *l = make(false); }
void __retarget_lock_init_recursive(_LOCK_T *l)       { *l = make(true); }
void __retarget_lock_close(_LOCK_T l)                 { end(&l, false); }
void __retarget_lock_close_recursive(_LOCK_T l)       { end(&l, true); }
void __retarget_lock_acquire(_LOCK_T l)               { take(own(&l), false, true); }
void __retarget_lock_acquire_recursive(_LOCK_T l)     { take(own(&l), true, true); }
int  __retarget_lock_try_acquire(_LOCK_T l)           { return take(own(&l), false, false); }
int  __retarget_lock_try_acquire_recursive(_LOCK_T l) { return take(own(&l), true, false); }
void __retarget_lock_release(_LOCK_T l)               { give(own(&l), false); }
void __retarget_lock_release_recursive(_LOCK_T l)     { give(own(&l), true); }
