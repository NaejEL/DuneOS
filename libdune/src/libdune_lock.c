/*
 * libdune — the locks PicoLibc's own code asks for (POSIX-04).
 *
 * The app libc is built without a thread model, so a member that guards shared
 * state calls __retarget_lock_*() and names one process-wide lock object. They
 * are real recursive locks over the exported pthread mutex: a thread of the app
 * that already owns one takes it again without waiting. libdune's environment
 * uses the libc lock, and the calendar members that read TZ will too.
 */

#include <pthread.h>
#include <stdbool.h>
#include <stdlib.h>

struct __lock {
    pthread_mutex_t mutex;
    pthread_t       owner;
    unsigned        depth;
    bool            heap;
};

typedef struct __lock *_LOCK_T;

struct __lock __lock___libc_recursive_mutex = { PTHREAD_MUTEX_INITIALIZER, 0, 0, false };

static void lock_new(_LOCK_T *lock)
{
    struct __lock *l = malloc(sizeof(*l));
    /* The libc has no way to report a lock it could not make, and a thread
     * that goes on without it races: the app ends here (not abort(), which
     * would pull the signal table in with every lock). */
    if (!l) __builtin_trap();
    pthread_mutex_init(&l->mutex, NULL);
    l->owner = 0;
    l->depth = 0;
    l->heap  = true;
    *lock = l;
}

static void lock_free(_LOCK_T lock)
{
    if (!lock) return;
    pthread_mutex_destroy(&lock->mutex);
    if (lock->heap) free(lock);
}

void __retarget_lock_init(_LOCK_T *lock)             { lock_new(lock); }
void __retarget_lock_init_recursive(_LOCK_T *lock)   { lock_new(lock); }
void __retarget_lock_close(_LOCK_T lock)             { lock_free(lock); }
void __retarget_lock_close_recursive(_LOCK_T lock)   { lock_free(lock); }

void __retarget_lock_acquire(_LOCK_T lock)
{
    pthread_mutex_lock(&lock->mutex);
}

void __retarget_lock_release(_LOCK_T lock)
{
    pthread_mutex_unlock(&lock->mutex);
}

/* `owner` is only ever equal to the caller when the caller wrote it, so the
 * unlocked read cannot see another thread's id as its own. */
void __retarget_lock_acquire_recursive(_LOCK_T lock)
{
    pthread_t self = pthread_self();
    if (__atomic_load_n(&lock->depth, __ATOMIC_ACQUIRE) &&
        __atomic_load_n(&lock->owner, __ATOMIC_ACQUIRE) == self) {
        lock->depth++;
        return;
    }
    pthread_mutex_lock(&lock->mutex);
    __atomic_store_n(&lock->owner, self, __ATOMIC_RELEASE);
    __atomic_store_n(&lock->depth, 1u, __ATOMIC_RELEASE);
}

void __retarget_lock_release_recursive(_LOCK_T lock)
{
    if (--lock->depth > 0) return;
    __atomic_store_n(&lock->owner, (pthread_t)0, __ATOMIC_RELEASE);
    pthread_mutex_unlock(&lock->mutex);
}
