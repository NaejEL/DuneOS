/*
 * POSIX threads over the OSAL. A handle is the address of an object of the kernel heap. The supervisor
 * wraps these calls for the apps (ownership, signals, reaping); a lock not yet initialised is its business too.
 *
 * Thread-specific values live with the task and are released by posix_task_end(), which the OSAL calls when a
 * task ends, in its own context, or when another task deletes it, in that one's.
 */
#include <errno.h>
#include <pthread.h>
#include <stdbool.h>
#include <stdlib.h>

#include "duneos/osal.h"
#include "posix_task.h"

#define THREAD_STACK_DEFAULT 3072
#define THREAD_PRIORITY      2    /* an app's (DUNEOS_APP_TASK_PRIORITY): a thread that spins must not hold up the kernel */
#define KEYS_MAX             16
#define DESTRUCTOR_ROUNDS    4

#define HANDLE(p)    ((uint32_t)(uintptr_t)(p))
#define OBJECT(T, h) ((T *)(uintptr_t)(h))

static osal_spinlock_t s_mux = OSAL_SPINLOCK_INIT;

/* --- Keys ------------------------------------------------------------------ */

static struct { bool used; void (*destructor)(void *); } s_keys[KEYS_MAX];

int pthread_key_create(pthread_key_t *key, void (*destructor)(void *))
{
    int rc = EAGAIN;
    osal_critical_enter(&s_mux);
    for (unsigned i = 0; i < KEYS_MAX && rc; i++) {
        if (s_keys[i].used) continue;
        s_keys[i].used = true;
        s_keys[i].destructor = destructor;
        *key = i;
        rc = 0;
    }
    osal_critical_exit(&s_mux);
    return rc;
}

int pthread_key_delete(pthread_key_t key)
{
    if (key >= KEYS_MAX || !s_keys[key].used) return EINVAL;
    s_keys[key].used = false;
    return 0;
}

static posix_key_value_t **values_of(osal_task_t task)
{
    osal_task_local_t *l = osal_task_local(task);
    return l ? (posix_key_value_t **)&l->keys : NULL;
}

void *pthread_getspecific(pthread_key_t key)
{
    posix_key_value_t **head = values_of(osal_task_current());
    for (posix_key_value_t *v = head ? *head : NULL; v; v = v->next)
        if (v->key == key) return (void *)v->value;
    return NULL;
}

int pthread_setspecific(pthread_key_t key, const void *value)
{
    if (key >= KEYS_MAX || !s_keys[key].used) return EINVAL;
    posix_key_value_t **p = values_of(osal_task_current());
    if (!p) return ENOMEM;
    for (; *p; p = &(*p)->next) {
        if ((*p)->key != key) continue;
        (*p)->value = value;
        return 0;
    }
    posix_key_value_t *v = malloc(sizeof(*v));
    if (!v) return ENOMEM;
    *v = (posix_key_value_t){ .key = key, .value = value };
    *p = v;
    return 0;
}

/* In the order the values were set; one a destructor sets again comes after all the others. */
static void values_release(osal_task_t task)
{
    posix_key_value_t **head = values_of(task);
    for (unsigned n = 0; head && *head && n < DESTRUCTOR_ROUNDS * KEYS_MAX; n++) {
        posix_key_value_t *v = *head;
        *head = v->next;
        void (*destructor)(void *) = s_keys[v->key].used ? s_keys[v->key].destructor : NULL;
        void *value = (void *)v->value;
        free(v);
        if (value && destructor) destructor(value);
    }
    while (head && *head) {
        posix_key_value_t *v = *head;
        *head = v->next;
        free(v);
    }
}

/* --- Threads --------------------------------------------------------------- */

typedef struct {
    void      *(*fn)(void *);
    void       *arg;
    void       *result;
    osal_sem_t  done;
    bool        detached;
    bool        finished;
} thread_t;

static void thread_free(thread_t *t)
{
    osal_sem_destroy(t->done);
    free(t);
}

static void thread_finish(thread_t *t)
{
    osal_critical_enter(&s_mux);
    t->finished = true;
    bool drop = t->detached;
    osal_critical_exit(&s_mux);
    if (drop) thread_free(t);
    else osal_sem_give(t->done);
}

static void posix_task_end(osal_task_t task)
{
    values_release(task);
    osal_task_local_t *l = osal_task_local(task);
    thread_t *t = l ? l->thread : NULL;
    if (!t) return;
    l->thread = NULL;
    thread_finish(t);
}

__attribute__((constructor)) static void install_hook(void)
{
    osal_set_task_end_hook(posix_task_end);
}

static void thread_entry(void *arg)
{
    thread_t *t = arg;
    osal_task_local(osal_task_current())->thread = t;
    pthread_exit(t->fn(t->arg));
}

int pthread_create(pthread_t *out, const pthread_attr_t *attr, void *(*fn)(void *), void *arg)
{
    if (!out || !fn) return EINVAL;
    thread_t *t = calloc(1, sizeof(*t));
    if (!t) return EAGAIN;
    t->fn = fn;
    t->arg = arg;
    t->detached = attr && attr->detachstate == PTHREAD_CREATE_DETACHED;
    t->done = osal_sem_create_binary();
    if (!t->done) {
        free(t);
        return EAGAIN;
    }
    *out = HANDLE(t);
    const osal_task_local_t *me = osal_task_local(osal_task_current());
    osal_task_config_t cfg = {
        .name = "pthread",
        .func = thread_entry,
        .arg = t,
        .stack_size = (uint32_t)(attr && attr->stacksize > 0 ? attr->stacksize : THREAD_STACK_DEFAULT),
        .priority = me && me->place_prio ? me->place_prio : THREAD_PRIORITY,
        .core_id = me && me->place_core ? me->place_core - 1 : OSAL_CORE_ANY,
    };
    if (osal_task_create(&cfg, NULL) != 0) {
        thread_free(t);
        return EAGAIN;
    }
    return 0;
}

int pthread_join(pthread_t thread, void **result)
{
    thread_t *t = OBJECT(thread_t, thread);
    if (!t) return ESRCH;
    if (thread == pthread_self()) return EDEADLK;
    if (t->detached) return EINVAL;
    osal_sem_take(t->done, OSAL_WAIT_FOREVER);
    if (result) *result = t->result;
    thread_free(t);
    return 0;
}

int pthread_detach(pthread_t thread)
{
    thread_t *t = OBJECT(thread_t, thread);
    if (!t) return ESRCH;
    osal_critical_enter(&s_mux);
    bool again = t->detached, drop = t->finished;
    t->detached = true;
    osal_critical_exit(&s_mux);
    if (again) return EINVAL;
    if (drop) thread_free(t);
    return 0;
}

void pthread_exit(void *result)
{
    osal_task_local_t *l = osal_task_local(osal_task_current());
    if (l && l->thread) ((thread_t *)l->thread)->result = result;
    osal_task_delete(NULL);
    __builtin_unreachable();
}

pthread_t pthread_self(void)
{
    osal_task_local_t *l = osal_task_local(osal_task_current());
    return l ? HANDLE(l->thread) : 0;
}

int pthread_once(pthread_once_t *once, void (*fn)(void))
{
    if (!once || !fn || !once->is_initialized) return EINVAL;
    osal_critical_enter(&s_mux);
    int state = once->init_executed;
    if (state == 0) once->init_executed = 1;
    osal_critical_exit(&s_mux);
    if (state == 0) {
        fn();
        __atomic_store_n(&once->init_executed, 2, __ATOMIC_RELEASE);
    }
    while (__atomic_load_n(&once->init_executed, __ATOMIC_ACQUIRE) != 2) osal_delay_ms(1);
    return 0;
}

int sched_yield(void)
{
    osal_task_yield();
    return 0;
}

/* --- Mutexes --------------------------------------------------------------- */

typedef struct {
    osal_mutex_t  plain;
    osal_rmutex_t recursive;
} mutex_t;

static mutex_t *mutex_of(const pthread_mutex_t *m)
{
    return m && *m != PTHREAD_MUTEX_INITIALIZER ? OBJECT(mutex_t, *m) : NULL;
}

int pthread_mutex_init(pthread_mutex_t *m, const pthread_mutexattr_t *attr)
{
    if (!m) return EINVAL;
    mutex_t *x = calloc(1, sizeof(*x));
    if (!x) return ENOMEM;
    if (attr && attr->type == PTHREAD_MUTEX_RECURSIVE) x->recursive = osal_rmutex_create();
    else x->plain = osal_mutex_create();
    if (!x->plain && !x->recursive) {
        free(x);
        return ENOMEM;
    }
    *m = HANDLE(x);
    return 0;
}

int pthread_mutex_destroy(pthread_mutex_t *m)
{
    if (!m) return EINVAL;
    mutex_t *x = mutex_of(m);
    if (!x) return *m ? 0 : EINVAL;
    if (x->plain) osal_mutex_destroy(x->plain);
    else osal_rmutex_destroy(x->recursive);
    free(x);
    *m = 0;
    return 0;
}

/* The start-up code of an SDK takes some before the first task, when nobody else can. */
static bool alone(void)
{
    return osal_task_current() == NULL;
}

static int mutex_take(pthread_mutex_t *m, uint32_t ms)
{
    if (m && *m == PTHREAD_MUTEX_INITIALIZER) {
        pthread_mutex_t fresh;
        int rc = pthread_mutex_init(&fresh, NULL);
        if (rc) return rc;
        pthread_mutex_t seen = PTHREAD_MUTEX_INITIALIZER;
        if (!__atomic_compare_exchange_n(m, &seen, fresh, false, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE))
            pthread_mutex_destroy(&fresh);
    }
    mutex_t *x = mutex_of(m);
    if (!x) return EINVAL;
    if (alone()) return 0;
    return -(x->plain ? osal_mutex_lock_timeout(x->plain, ms) : osal_rmutex_lock(x->recursive, ms));
}

int pthread_mutex_lock(pthread_mutex_t *m)
{
    return mutex_take(m, OSAL_WAIT_FOREVER);
}

int pthread_mutex_trylock(pthread_mutex_t *m)
{
    int rc = mutex_take(m, 0);
    return rc == ETIMEDOUT || rc == EDEADLK ? EBUSY : rc;
}

int pthread_mutex_timedlock(pthread_mutex_t *m, const struct timespec *abstime)
{
    return abstime ? mutex_take(m, posix_ms_until(abstime)) : EINVAL;
}

int pthread_mutex_unlock(pthread_mutex_t *m)
{
    mutex_t *x = mutex_of(m);
    if (!x) return EINVAL;
    if (alone()) return 0;
    return -(x->plain ? osal_mutex_unlock(x->plain) : osal_rmutex_unlock(x->recursive));
}

/* --- Condition variables ---------------------------------------------------- */

/* A waiter is woken by its own semaphore, so a thread that starts to wait later never takes its wake. */
typedef struct waiter {
    struct waiter    *next;
    bool              woken;
    osal_static_sem_t storage;
    osal_sem_t        sem;
} waiter_t;

typedef struct {
    osal_spinlock_t mux;
    waiter_t       *first;
} cond_t;

int pthread_cond_init(pthread_cond_t *c, const pthread_condattr_t *attr)
{
    (void)attr;
    if (!c) return EINVAL;
    cond_t *x = osal_mem_aligned_alloc(16, sizeof(*x), OSAL_MEM_INTERNAL);
    if (!x) return ENOMEM;
    *x = (cond_t){ .mux = OSAL_SPINLOCK_INIT };
    *c = HANDLE(x);
    return 0;
}

int pthread_cond_destroy(pthread_cond_t *c)
{
    if (!c || !*c) return EINVAL;
    if (*c == PTHREAD_COND_INITIALIZER) return 0;
    cond_t *x = OBJECT(cond_t, *c);
    if (x->first) return EBUSY;
    osal_mem_free(x);
    *c = 0;
    return 0;
}

static int cond_ready(pthread_cond_t *c)
{
    if (!c || !*c) return EINVAL;
    if (*c != PTHREAD_COND_INITIALIZER) return 0;
    pthread_cond_t fresh, seen = PTHREAD_COND_INITIALIZER;
    int rc = pthread_cond_init(&fresh, NULL);
    if (rc) return rc;
    if (!__atomic_compare_exchange_n(c, &seen, fresh, false, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE))
        pthread_cond_destroy(&fresh);
    return 0;
}

static int cond_wake(pthread_cond_t *c, bool all)
{
    int rc = cond_ready(c);
    if (rc) return rc;
    cond_t *x = OBJECT(cond_t, *c);
    osal_critical_enter(&x->mux);
    for (waiter_t *w = x->first; w; w = all ? x->first : NULL) {
        x->first = w->next;
        w->woken = true;
        osal_sem_give(w->sem);
    }
    osal_critical_exit(&x->mux);
    return 0;
}

int pthread_cond_signal(pthread_cond_t *c)    { return cond_wake(c, false); }
int pthread_cond_broadcast(pthread_cond_t *c) { return cond_wake(c, true); }

static int cond_wait(pthread_cond_t *c, pthread_mutex_t *m, uint32_t ms)
{
    int rc = cond_ready(c);
    if (rc) return rc;
    cond_t *x = OBJECT(cond_t, *c);
    waiter_t w = { 0 };
    w.sem = osal_sem_create_binary_static(&w.storage);
    osal_critical_enter(&x->mux);
    waiter_t **p = &x->first;
    while (*p) p = &(*p)->next;
    *p = &w;
    osal_critical_exit(&x->mux);

    rc = pthread_mutex_unlock(m);
    if (rc == 0) (void)osal_sem_take(w.sem, ms);

    osal_critical_enter(&x->mux);
    bool woken = w.woken;
    for (p = &x->first; *p; p = &(*p)->next) {
        if (*p != &w) continue;
        *p = w.next;
        break;
    }
    osal_critical_exit(&x->mux);
    if (rc) return rc;
    rc = pthread_mutex_lock(m);
    return rc ? rc : woken ? 0 : ETIMEDOUT;
}

int pthread_cond_wait(pthread_cond_t *c, pthread_mutex_t *m)
{
    return cond_wait(c, m, OSAL_WAIT_FOREVER);
}

int pthread_cond_timedwait(pthread_cond_t *c, pthread_mutex_t *m, const struct timespec *abstime)
{
    return abstime ? cond_wait(c, m, posix_ms_until(abstime)) : EINVAL;
}

/* --- Read-write locks ------------------------------------------------------- */

typedef struct {
    pthread_mutex_t mutex;
    pthread_cond_t  change;
    unsigned        readers;
    unsigned        writers_waiting;
    osal_task_t     writer;
} rwlock_t;

int pthread_rwlock_init(pthread_rwlock_t *rw, const pthread_rwlockattr_t *attr)
{
    (void)attr;
    if (!rw) return EINVAL;
    rwlock_t *x = calloc(1, sizeof(*x));
    if (!x) return ENOMEM;
    if (pthread_mutex_init(&x->mutex, NULL) != 0 || pthread_cond_init(&x->change, NULL) != 0) {
        pthread_mutex_destroy(&x->mutex);
        free(x);
        return ENOMEM;
    }
    *rw = HANDLE(x);
    return 0;
}

int pthread_rwlock_destroy(pthread_rwlock_t *rw)
{
    if (!rw || !*rw) return EINVAL;
    if (*rw == PTHREAD_RWLOCK_INITIALIZER) return 0;
    rwlock_t *x = OBJECT(rwlock_t, *rw);
    if (x->readers || x->writer || x->writers_waiting) return EBUSY;
    pthread_cond_destroy(&x->change);
    pthread_mutex_destroy(&x->mutex);
    free(x);
    *rw = 0;
    return 0;
}

/* abstime NULL waits for ever; `try` does not wait. */
static int rw_take(pthread_rwlock_t *rw, bool write, bool try, const struct timespec *abstime)
{
    if (rw && *rw == PTHREAD_RWLOCK_INITIALIZER) {
        pthread_rwlock_t fresh, seen = PTHREAD_RWLOCK_INITIALIZER;
        int rc = pthread_rwlock_init(&fresh, NULL);
        if (rc) return rc;
        if (!__atomic_compare_exchange_n(rw, &seen, fresh, false, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE))
            pthread_rwlock_destroy(&fresh);
    }
    if (!rw || !*rw) return EINVAL;
    rwlock_t *x = OBJECT(rwlock_t, *rw);
    int rc = pthread_mutex_lock(&x->mutex);
    if (rc) return rc;
    if (x->writer == osal_task_current()) {
        rc = EDEADLK;
    } else {
        x->writers_waiting += write;
        while (rc == 0 && (x->writer || (write ? x->readers != 0 : x->writers_waiting != 0)))
            rc = try ? EBUSY
                     : abstime ? pthread_cond_timedwait(&x->change, &x->mutex, abstime)
                               : pthread_cond_wait(&x->change, &x->mutex);
        x->writers_waiting -= write;
        if (rc == 0 && write) x->writer = osal_task_current();
        else if (rc == 0) x->readers++;
        else if (write) pthread_cond_broadcast(&x->change);
    }
    pthread_mutex_unlock(&x->mutex);
    return rc;
}

int pthread_rwlock_rdlock(pthread_rwlock_t *rw)    { return rw_take(rw, false, false, NULL); }
int pthread_rwlock_tryrdlock(pthread_rwlock_t *rw) { return rw_take(rw, false, true, NULL); }
int pthread_rwlock_wrlock(pthread_rwlock_t *rw)    { return rw_take(rw, true, false, NULL); }
int pthread_rwlock_trywrlock(pthread_rwlock_t *rw) { return rw_take(rw, true, true, NULL); }

int pthread_rwlock_timedrdlock(pthread_rwlock_t *rw, const struct timespec *abstime)
{
    return abstime ? rw_take(rw, false, false, abstime) : EINVAL;
}

int pthread_rwlock_timedwrlock(pthread_rwlock_t *rw, const struct timespec *abstime)
{
    return abstime ? rw_take(rw, true, false, abstime) : EINVAL;
}

int pthread_rwlock_unlock(pthread_rwlock_t *rw)
{
    if (!rw || !*rw || *rw == PTHREAD_RWLOCK_INITIALIZER) return EINVAL;
    rwlock_t *x = OBJECT(rwlock_t, *rw);
    int rc = pthread_mutex_lock(&x->mutex);
    if (rc) return rc;
    if (x->writer == osal_task_current()) x->writer = NULL;
    else if (!x->writer && x->readers) x->readers--;
    else rc = EPERM;
    if (rc == 0) pthread_cond_broadcast(&x->change);
    pthread_mutex_unlock(&x->mutex);
    return rc;
}
