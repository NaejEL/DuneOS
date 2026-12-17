/*
 * libdune — POSIX thread & semaphore wrappers (ABI v3).
 *
 * Thin dispatch to the kernel's pthread / sem implementations (ESP-IDF over
 * FreeRTOS).  The concrete struct types are defined by ESP-IDF, not by the
 * libc, so they are identical whichever libc.
 */

#include <duneos/api.h>   /* sem_t defined here via __has_include */
#include <errno.h>
#include <pthread.h>
#include <stdlib.h>

extern const duneos_api_t *__duneos_api_ptr;

/* -------------------------------------------------------------------------
 * pthreads
 * ---------------------------------------------------------------------- */

extern void duneos_key_thread_exit(void);

typedef struct {
    void *(*fn)(void *);
    void  *arg;
} thread_start_t;

/* The thread's values are released, destructors first, however it ends. */
static void *thread_start(void *p)
{
    thread_start_t s = *(thread_start_t *)p;
    free(p);
    void *ret = s.fn(s.arg);
    duneos_key_thread_exit();
    return ret;
}

int pthread_create(pthread_t *t, const pthread_attr_t *attr,
                   void *(*fn)(void *), void *arg)
{
    thread_start_t *start = malloc(sizeof(*start));
    if (!start) return EAGAIN;
    start->fn  = fn;
    start->arg = arg;
    int rc = __duneos_api_ptr->thread.pthread_create(t, attr, thread_start, start);
    if (rc != 0) free(start);
    return rc;
}

int pthread_join(pthread_t t, void **ret)
{
    return __duneos_api_ptr->thread.pthread_join(t, ret);
}

void pthread_exit(void *val)
{
    duneos_key_thread_exit();
    __duneos_api_ptr->thread.pthread_exit(val);
    __builtin_unreachable();
}

pthread_t pthread_self(void)
{
    return __duneos_api_ptr->thread.pthread_self();
}

int pthread_mutex_init(pthread_mutex_t *m, const pthread_mutexattr_t *a)
{
    return __duneos_api_ptr->thread.pthread_mutex_init(m, a);
}

int pthread_mutex_destroy(pthread_mutex_t *m)
{
    return __duneos_api_ptr->thread.pthread_mutex_destroy(m);
}

int pthread_mutex_lock(pthread_mutex_t *m)
{
    return __duneos_api_ptr->thread.pthread_mutex_lock(m);
}

int pthread_mutex_trylock(pthread_mutex_t *m)
{
    return __duneos_api_ptr->thread.pthread_mutex_trylock(m);
}

int pthread_mutex_unlock(pthread_mutex_t *m)
{
    return __duneos_api_ptr->thread.pthread_mutex_unlock(m);
}

/* -------------------------------------------------------------------------
 * POSIX semaphores
 * ---------------------------------------------------------------------- */

int sem_init(sem_t *s, int pshared, unsigned val)
{
    return __duneos_api_ptr->thread.sem_init(s, pshared, val);
}

int sem_destroy(sem_t *s)
{
    return __duneos_api_ptr->thread.sem_destroy(s);
}

int sem_wait(sem_t *s)
{
    return __duneos_api_ptr->thread.sem_wait(s);
}

int sem_trywait(sem_t *s)
{
    return __duneos_api_ptr->thread.sem_trywait(s);
}

int sem_post(sem_t *s)
{
    return __duneos_api_ptr->thread.sem_post(s);
}
