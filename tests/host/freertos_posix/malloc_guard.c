/*
 * malloc_guard.c — the GCC/Posix port preempts a task with a signal, and libc is not
 * async-signal-safe: a task preempted inside malloc() holds the arena lock, one preempted
 * inside pthread_join() (the idle task reclaiming a deleted task, in the port's
 * vPortCancelThread) holds the lock of libc's thread-stack cache, and the next task that
 * allocates or creates a thread waits for it forever, because the preempted one only runs
 * again when that task gives up the core. The host conformance run links with --wrap for
 * the allocator entry points and pthread_join, so signals are blocked for the duration
 * of each call.
 */
#include <pthread.h>
#include <signal.h>
#include <stddef.h>

void *__real_malloc(size_t size);
void *__real_calloc(size_t n, size_t size);
void *__real_realloc(void *ptr, size_t size);
void *__real_aligned_alloc(size_t align, size_t size);
void __real_free(void *ptr);
int __real_pthread_join(pthread_t thread, void **retval);

#define GUARDED(call)                                  \
    sigset_t all, old;                                 \
    sigfillset(&all);                                  \
    pthread_sigmask(SIG_BLOCK, &all, &old);            \
    call;                                              \
    pthread_sigmask(SIG_SETMASK, &old, NULL)

void *__wrap_malloc(size_t size)
{
    void *p;
    GUARDED(p = __real_malloc(size));
    return p;
}

void *__wrap_calloc(size_t n, size_t size)
{
    void *p;
    GUARDED(p = __real_calloc(n, size));
    return p;
}

void *__wrap_realloc(void *ptr, size_t size)
{
    void *p;
    GUARDED(p = __real_realloc(ptr, size));
    return p;
}

void *__wrap_aligned_alloc(size_t align, size_t size)
{
    void *p;
    GUARDED(p = __real_aligned_alloc(align, size));
    return p;
}

void __wrap_free(void *ptr)
{
    GUARDED(__real_free(ptr));
}

int __wrap_pthread_join(pthread_t thread, void **retval)
{
    int rc;
    GUARDED(rc = __real_pthread_join(thread, retval));
    return rc;
}
