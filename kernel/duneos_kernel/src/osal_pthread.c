/*
 * osal_pthread.c — host OSAL backend (Phase 26, ADR 050).
 *
 * The off-target counterpart to osal_freertos.c: it implements duneos/osal.h
 * with POSIX pthreads + standard C so OSAL-dependent core logic (supervisor
 * completion, mailbox IPC, slot bookkeeping) is host-testable under gcc without
 * ESP-IDF — the tests/host/ pattern. It is NOT in the ESP-IDF kernel build;
 * kernel/duneos_kernel/CMakeLists.txt compiles only osal_freertos.c. The whole
 * file is guarded by #ifndef ESP_PLATFORM so, were it ever handed to the target
 * compiler, it would expand to nothing (a no-op translation unit).
 *
 * Error convention (ADR 001): int-returning calls yield 0 on success, -errno
 * on failure.
 *
 * Host/target deviations (mirrored in docs/adr/050-osal-boundary.md, "Backends"):
 *   - Semaphores are a counting semaphore built on pthread_mutex + pthread_cond
 *     rather than POSIX sem_t. pthread_cond is chosen over sem_t because its
 *     timed wait (pthread_cond_timedwait) is portable across host libcs, whereas
 *     sem_timedwait is absent on some (e.g. macOS). A binary semaphore is a
 *     counting semaphore with max_count = 1.
 *   - osal_sem_give_from_isr / osal_queue_send_from_isr degrade to their
 *     non-ISR forms: the host has no interrupt context. They always report
 *     *higher_prio_task_woken = false. Host tests therefore stay on logic that
 *     does not depend on ISR semantics (the ADR documents this risk).
 *   - osal_critical_enter/exit serialize on a single process-global recursive
 *     mutex: the host has no portMUX. The on-target per-spinlock granularity is
 *     collapsed to one lock; correctness (mutual exclusion, nesting) holds, only
 *     the granularity differs. The _ISR variants are identical to the non-ISR
 *     ones here.
 *   - osal_task_create_static degrades to a plain pthread: the caller-owned
 *     StaticTask_t / stack buffers and the Xtensa 16-byte alignment contract
 *     are meaningless on host and ignored; use_psram_stack, priority and
 *     core_id are likewise ignored (SCHED_OTHER, no pinning).
 *   - Delete and suspend of ANOTHER task take effect at that task's next OSAL
 *     blocking call, osal_delay_ms or osal_task_yield, not at once: a delete
 *     is pthread_cancel + join with cancellation enabled only inside those
 *     calls, so a task blocked in a raw pthread wait is waited for, and a task
 *     spinning with no OSAL call is never stopped. The task-local semaphore's
 *     destructor runs in the dying thread, before osal_task_delete returns.
 *     A task function that returns is tolerated (the handle then waits to be
 *     deleted), which the contract forbids. A suspend of another task returns
 *     once that task is in an OSAL wait, a delay or the park (C20): one that
 *     spins with no OSAL call is waited for, as a delete waits for it. Clause by clause: ADR 050,
 *     "OSAL-05: the backend contract".
 *   - osal_uptime_ms reads CLOCK_MONOTONIC directly (clock_gettime) rather than
 *     the arch HAL's duneos_hal_monotonic_us(), which has no host implementation.
 *   - osal_mem_* map every capability class onto the one libc heap, and
 *     osal_mem_info reports zeros; osal_task_stack_high_water reports
 *     UINT32_MAX (no stack introspection); osal_timer_* run the callback from
 *     a detached thread per started timer.
 *   - osal_in_isr is always false, osal_ms_to_ticks counts 1 kHz ticks and
 *     osal_max_priority is 24 (the ESP-IDF default, 25 levels).
 *   - osal_mutex_* is an error-checking pthread mutex: an unlock by a task
 *     that does not hold it is -EPERM, as on FreeRTOS.
 *   - osal_panic_print writes to stderr (fprintf), never to klog/dprintf.
 */
#ifndef ESP_PLATFORM

#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif

#include "duneos/osal.h"

#include <errno.h>
#include <pthread.h>
#include <sched.h>
#include <stdarg.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

/* --- Timed-wait deadline helper --------------------------------------------
 * pthread_cond_timedwait takes an absolute CLOCK_REALTIME deadline. Translate a
 * relative millisecond timeout into one; OSAL_WAIT_FOREVER is handled by the
 * callers (they loop on the untimed pthread_cond_wait instead). */
static void deadline_from_now_ms(struct timespec *ts, uint32_t timeout_ms)
{
    clock_gettime(CLOCK_REALTIME, ts);
    ts->tv_sec  += (time_t)(timeout_ms / 1000u);
    ts->tv_nsec += (long)(timeout_ms % 1000u) * 1000000L;
    if (ts->tv_nsec >= 1000000000L) {
        ts->tv_sec  += 1;
        ts->tv_nsec -= 1000000000L;
    }
}

/* --- Tasks ----------------------------------------------------------------- */

typedef struct {
    pthread_t        thread;
    osal_task_func_t func;
    void            *arg;
    pthread_mutex_t  m;
    pthread_cond_t   resumed;
    bool             suspended;
    bool             self_deleted;
    int              off;          /* inside an OSAL wait, delay or park: runs nothing [C20] */
} osal_host_task_t;

static _Thread_local osal_host_task_t *g_self;

static void unlock_cleanup(void *m)
{
    pthread_mutex_unlock((pthread_mutex_t *)m);
}

static void task_off_enter(void)
{
    if (g_self) __atomic_add_fetch(&g_self->off, 1, __ATOMIC_SEQ_CST);
}

static void task_off_leave(void)
{
    if (g_self) __atomic_sub_fetch(&g_self->off, 1, __ATOMIC_SEQ_CST);
}

/* A task is cancelled only while it sits in an OSAL blocking call: it starts
 * with cancellation disabled and these calls enable it for the wait alone. A
 * task blocked anywhere else (a raw pthread wait in a test double) is waited
 * for by osal_task_delete instead of killed. */
static int wait_cancellable(pthread_cond_t *cv, pthread_mutex_t *m, const struct timespec *deadline)
{
    int cs;
    int rc;
    task_off_enter();
    pthread_cleanup_push(unlock_cleanup, m);
    pthread_setcancelstate(PTHREAD_CANCEL_ENABLE, &cs);
    rc = deadline ? pthread_cond_timedwait(cv, m, deadline) : pthread_cond_wait(cv, m);
    pthread_setcancelstate(cs, NULL);
    pthread_cleanup_pop(0);
    task_off_leave();
    return rc;
}

static void task_park(osal_host_task_t *t)
{
    pthread_mutex_lock(&t->m);
    while (t->suspended) {
        wait_cancellable(&t->resumed, &t->m, NULL);
    }
    pthread_mutex_unlock(&t->m);
}

/* Where a delete or a suspend aimed at a running task takes effect. */
static void task_checkpoint(void)
{
    int cs;
    pthread_setcancelstate(PTHREAD_CANCEL_ENABLE, &cs);
    pthread_testcancel();
    pthread_setcancelstate(cs, NULL);
    if (g_self) {
        task_park(g_self);
    }
}

static void task_destroy(osal_host_task_t *t)
{
    pthread_cond_destroy(&t->resumed);
    pthread_mutex_destroy(&t->m);
    free(t);
}

static void task_exit_cleanup(void *raw)
{
    osal_host_task_t *t = (osal_host_task_t *)raw;
    if (t->self_deleted) {
        pthread_detach(pthread_self());
        task_destroy(t);
    }
    g_self = NULL;
}

static void *task_trampoline(void *raw)
{
    osal_host_task_t *t = (osal_host_task_t *)raw;
    g_self = t;
    pthread_setcancelstate(PTHREAD_CANCEL_DISABLE, NULL);
    pthread_cleanup_push(task_exit_cleanup, t);
    t->func(t->arg);
    pthread_cleanup_pop(1);
    return NULL;
}

static int host_task_spawn(const osal_task_config_t *cfg, osal_task_t *out_handle)
{
    if (!cfg || !cfg->func) {
        return -EINVAL;
    }
    osal_host_task_t *t = calloc(1, sizeof(*t));
    if (!t) {
        return -ENOMEM;
    }
    t->func = cfg->func;
    t->arg  = cfg->arg;
    pthread_mutex_init(&t->m, NULL);
    pthread_cond_init(&t->resumed, NULL);
    if (pthread_create(&t->thread, NULL, task_trampoline, t) != 0) {
        task_destroy(t);
        return -EAGAIN;
    }
    if (out_handle) {
        *out_handle = t;
    }
    return 0;
}

int osal_task_create_static(const osal_task_config_t *cfg, osal_task_t *out_handle)
{
    return host_task_spawn(cfg, out_handle);
}

int osal_task_create(const osal_task_config_t *cfg, osal_task_t *out_handle)
{
    return host_task_spawn(cfg, out_handle);
}

void osal_task_delete(osal_task_t handle)
{
    osal_host_task_t *t = handle ? (osal_host_task_t *)handle : g_self;
    if (!t) {
        return;
    }
    if (t == g_self) {
        t->self_deleted = true;
        pthread_exit(NULL);
    }
    pthread_cancel(t->thread);
    pthread_join(t->thread, NULL);
    task_destroy(t);
}

void osal_task_suspend(osal_task_t handle)
{
    osal_host_task_t *t = handle ? (osal_host_task_t *)handle : g_self;
    if (!t) {
        return;
    }
    pthread_mutex_lock(&t->m);
    t->suspended = true;
    pthread_mutex_unlock(&t->m);
    if (t == g_self) {
        task_park(t);
        return;
    }
    /* C20: return once the task runs nothing. A task in an OSAL wait or delay is off
     * at once; one running reaches its next OSAL call and parks there. */
    while (!__atomic_load_n(&t->off, __ATOMIC_SEQ_CST)) {
        struct timespec nap = { 0, 50000 };
        nanosleep(&nap, NULL);
    }
}

void osal_task_resume(osal_task_t handle)
{
    osal_host_task_t *t = (osal_host_task_t *)handle;
    if (!t) {
        return;
    }
    pthread_mutex_lock(&t->m);
    t->suspended = false;
    pthread_cond_broadcast(&t->resumed);
    pthread_mutex_unlock(&t->m);
}

void osal_task_yield(void)
{
    sched_yield();
    task_checkpoint();
}

osal_task_t osal_task_current(void) { return g_self; }

const char *osal_task_name(osal_task_t handle) { (void)handle; return "host"; }

/* No stack introspection on the host: report a task that never ran low. */
uint32_t osal_task_stack_high_water(osal_task_t handle) { (void)handle; return UINT32_MAX; }

/* 0: unknown. A caller measuring the room below its stack pointer then reads none. */
uintptr_t osal_task_stack_start(osal_task_t handle) { (void)handle; return 0; }

int osal_core_id(void) { return 0; }

void osal_yield_from_isr(bool woken) { (void)woken; }

static osal_stack_overflow_fn g_overflow_handler;

void osal_set_stack_overflow_handler(osal_stack_overflow_fn fn)
{
    g_overflow_handler = fn;
}

/* Test seam for the conformance runner: the host has no stack-overflow
 * detection, so the runner stands in for the scheduler's detection point. */
bool osal_host_stack_overflow_dispatch(osal_task_t task, const char *name)
{
    osal_stack_overflow_fn fn = g_overflow_handler;
    return fn ? fn(task, name) : false;
}

/* --- Timers ---------------------------------------------------------------- */

typedef struct {
    uint32_t       period_ms;
    bool            auto_reload;
    osal_timer_cb_t cb;
    void           *arg;
} osal_host_timer_t;

static void *timer_thread(void *raw)
{
    osal_host_timer_t *t = (osal_host_timer_t *)raw;
    do {
        osal_delay_ms(t->period_ms);
        t->cb(t->arg);
    } while (t->auto_reload);
    return NULL;
}

osal_timer_t osal_timer_create(const char *name, uint32_t period_ms, bool auto_reload,
                               osal_timer_cb_t cb, void *arg)
{
    (void)name;
    if (!cb) {
        return NULL;
    }
    osal_host_timer_t *t = calloc(1, sizeof(*t));
    if (!t) {
        return NULL;
    }
    t->period_ms   = period_ms;
    t->auto_reload = auto_reload;
    t->cb          = cb;
    t->arg         = arg;
    return t;
}

/* The host keeps no caller storage: the object is made on the heap, as osal_timer_create's. */
osal_timer_t osal_timer_create_static(const char *name, uint32_t period_ms, bool auto_reload,
                                      osal_timer_cb_t cb, osal_static_timer_t *storage)
{
    return storage ? osal_timer_create(name, period_ms, auto_reload, cb, NULL) : NULL;
}

int osal_timer_start_from_isr(osal_timer_t timer, bool *higher_prio_task_woken)
{
    if (higher_prio_task_woken) {
        *higher_prio_task_woken = false;
    }
    return osal_timer_start(timer);
}

int osal_timer_start(osal_timer_t timer)
{
    if (!timer) {
        return -EINVAL;
    }
    pthread_t th;
    if (pthread_create(&th, NULL, timer_thread, timer) != 0) {
        return -EAGAIN;
    }
    pthread_detach(th);
    return 0;
}

/* --- Memory ---------------------------------------------------------------- */

/* Every capability class is the one process heap; EXTERNAL falling back to it
 * mirrors the target without PSRAM. */
void *osal_mem_alloc(size_t size, uint32_t flags)
{
    return osal_mem_class_valid(flags) ? malloc(size) : NULL;
}

void *osal_mem_calloc(size_t n, size_t size, uint32_t flags)
{
    return osal_mem_class_valid(flags) ? calloc(n, size) : NULL;
}

void *osal_mem_realloc(void *ptr, size_t size, uint32_t flags)
{
    return osal_mem_class_valid(flags) ? realloc(ptr, size) : NULL;
}

void *osal_mem_aligned_alloc(size_t align, size_t size, uint32_t flags)
{
    if (!osal_mem_class_valid(flags)) {
        return NULL;
    }
    void *p = NULL;
    if (align < sizeof(void *)) {
        align = sizeof(void *);
    }
    return posix_memalign(&p, align, size) == 0 ? p : NULL;
}

void osal_mem_free(void *ptr)
{
    free(ptr);
}

void osal_mem_info(uint32_t flags, osal_mem_info_t *out)
{
    (void)flags;
    memset(out, 0, sizeof(*out));
}

/* --- Delays / time --------------------------------------------------------- */

void osal_delay_ms(uint32_t ms)
{
    struct timespec req = {
        .tv_sec  = (time_t)(ms / 1000u),
        .tv_nsec = (long)(ms % 1000u) * 1000000L,
    };
    task_checkpoint();
    int cs;
    task_off_enter();
    pthread_setcancelstate(PTHREAD_CANCEL_ENABLE, &cs);
    while (nanosleep(&req, &req) != 0 && errno == EINTR) {
        /* resume the remaining interval */
    }
    pthread_setcancelstate(cs, NULL);
    task_off_leave();
    task_checkpoint();
}

uint32_t osal_uptime_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint32_t)((uint64_t)ts.tv_sec * 1000u + (uint64_t)ts.tv_nsec / 1000000u);
}

/* --- Mutexes --------------------------------------------------------------- */

osal_mutex_t osal_mutex_create(void)
{
    pthread_mutex_t *m = malloc(sizeof(*m));
    if (!m) {
        return NULL;
    }
    pthread_mutexattr_t attr;
    pthread_mutexattr_init(&attr);
    pthread_mutexattr_settype(&attr, PTHREAD_MUTEX_ERRORCHECK);
    int rc = pthread_mutex_init(m, &attr);
    pthread_mutexattr_destroy(&attr);
    if (rc != 0) {
        free(m);
        return NULL;
    }
    return (osal_mutex_t)m;
}

int osal_mutex_lock(osal_mutex_t mutex)
{
    if (!mutex) {
        return -EINVAL;
    }
    return (pthread_mutex_lock((pthread_mutex_t *)mutex) == 0) ? 0 : -EBUSY;
}

int osal_mutex_lock_timeout(osal_mutex_t mutex, uint32_t timeout_ms)
{
    if (!mutex) {
        return -EINVAL;
    }
    if (timeout_ms == OSAL_WAIT_FOREVER) {
        return osal_mutex_lock(mutex);
    }
    struct timespec deadline;
    clock_gettime(CLOCK_REALTIME, &deadline);
    deadline.tv_sec  += (time_t)(timeout_ms / 1000u);
    deadline.tv_nsec += (long)(timeout_ms % 1000u) * 1000000L;
    if (deadline.tv_nsec >= 1000000000L) {
        deadline.tv_sec++;
        deadline.tv_nsec -= 1000000000L;
    }
    return (pthread_mutex_timedlock((pthread_mutex_t *)mutex, &deadline) == 0) ? 0 : -ETIMEDOUT;
}

int osal_mutex_trylock(osal_mutex_t mutex)
{
    if (!mutex) {
        return -EINVAL;
    }
    return (pthread_mutex_trylock((pthread_mutex_t *)mutex) == 0) ? 0 : -EBUSY;
}

int osal_mutex_unlock(osal_mutex_t mutex)
{
    if (!mutex) {
        return -EINVAL;
    }
    return (pthread_mutex_unlock((pthread_mutex_t *)mutex) == 0) ? 0 : -EPERM;
}

void osal_mutex_destroy(osal_mutex_t mutex)
{
    if (mutex) {
        pthread_mutex_destroy((pthread_mutex_t *)mutex);
        free(mutex);
    }
}

/* --- Binary + counting semaphores ------------------------------------------ */

typedef struct {
    pthread_mutex_t m;
    pthread_cond_t  cv;
    uint32_t        count;
    uint32_t        max;
} osal_host_sem_t;

_Static_assert(sizeof(osal_host_sem_t) <= sizeof(osal_static_sem_t), "a static semaphore holds one");

static osal_sem_t sem_init(osal_host_sem_t *s, uint32_t max_count, uint32_t initial_count)
{
    if (pthread_mutex_init(&s->m, NULL) != 0) {
        return NULL;
    }
    if (pthread_cond_init(&s->cv, NULL) != 0) {
        pthread_mutex_destroy(&s->m);
        return NULL;
    }
    s->count = initial_count;
    s->max   = max_count;
    return (osal_sem_t)s;
}

static osal_sem_t sem_create(uint32_t max_count, uint32_t initial_count)
{
    if (max_count == 0 || initial_count > max_count) {
        return NULL;
    }
    osal_host_sem_t *s = malloc(sizeof(osal_static_sem_t));    /* one handle, one size: osal.h */
    if (s && !sem_init(s, max_count, initial_count)) {
        free(s);
        s = NULL;
    }
    return (osal_sem_t)s;
}

osal_sem_t osal_sem_create_binary(void)
{
    return sem_create(1, 0);
}

/* The host keeps no caller storage: the semaphore is made on the heap. */
osal_sem_t osal_sem_create_binary_static(osal_static_sem_t *storage)
{
    return storage ? sem_init((osal_host_sem_t *)storage, 1, 0) : NULL;
}

osal_sem_t osal_sem_create_counting(uint32_t max_count, uint32_t initial_count)
{
    return sem_create(max_count, initial_count);
}

int osal_sem_take(osal_sem_t sem, uint32_t timeout_ms)
{
    if (!sem) {
        return -EINVAL;
    }
    osal_host_sem_t *s = (osal_host_sem_t *)sem;
    int rc = 0;
    pthread_mutex_lock(&s->m);
    if (timeout_ms == OSAL_WAIT_FOREVER) {
        while (s->count == 0) {
            wait_cancellable(&s->cv, &s->m, NULL);
        }
    } else {
        struct timespec deadline;
        deadline_from_now_ms(&deadline, timeout_ms);
        while (s->count == 0) {
            if (wait_cancellable(&s->cv, &s->m, &deadline) == ETIMEDOUT) {
                rc = -ETIMEDOUT;
                break;
            }
        }
    }
    if (rc == 0) {
        s->count--;
    }
    pthread_mutex_unlock(&s->m);
    task_checkpoint();
    return rc;
}

int osal_sem_give(osal_sem_t sem)
{
    if (!sem) {
        return -EINVAL;
    }
    osal_host_sem_t *s = (osal_host_sem_t *)sem;
    int rc = 0;
    pthread_mutex_lock(&s->m);
    if (s->count < s->max) {
        s->count++;
        pthread_cond_signal(&s->cv);
    } else {
        rc = -EOVERFLOW;
    }
    pthread_mutex_unlock(&s->m);
    return rc;
}

int osal_sem_give_from_isr(osal_sem_t sem, bool *higher_prio_task_woken)
{
    if (higher_prio_task_woken) {
        *higher_prio_task_woken = false;
    }
    return osal_sem_give(sem);
}

void osal_sem_destroy(osal_sem_t sem)
{
    if (sem) {
        osal_host_sem_t *s = (osal_host_sem_t *)sem;
        pthread_cond_destroy(&s->cv);
        pthread_mutex_destroy(&s->m);
        free(s);
    }
}

/* --- Queues / mailboxes (IPC) ----------------------------------------------
 * Bounded FIFO guarded by a mutex + two condition variables (not-empty for
 * receivers, not-full for senders). */

typedef struct {
    pthread_mutex_t m;
    pthread_cond_t  not_empty;
    pthread_cond_t  not_full;
    uint8_t        *buf;
    uint32_t        item_size;
    uint32_t        length;
    uint32_t        count;
    uint32_t        head;
    uint32_t        tail;
} osal_host_queue_t;

osal_queue_t osal_queue_create(uint32_t length, uint32_t item_size)
{
    if (length == 0 || item_size == 0) {
        return NULL;
    }
    osal_host_queue_t *q = calloc(1, sizeof(*q));
    if (!q) {
        return NULL;
    }
    q->buf = malloc((size_t)length * item_size);
    if (!q->buf) {
        free(q);
        return NULL;
    }
    if (pthread_mutex_init(&q->m, NULL) != 0 ||
        pthread_cond_init(&q->not_empty, NULL) != 0 ||
        pthread_cond_init(&q->not_full, NULL) != 0) {
        free(q->buf);
        free(q);
        return NULL;
    }
    q->item_size = item_size;
    q->length    = length;
    return (osal_queue_t)q;
}

int osal_queue_send(osal_queue_t queue, const void *item, uint32_t timeout_ms)
{
    if (!queue || !item) {
        return -EINVAL;
    }
    osal_host_queue_t *q = (osal_host_queue_t *)queue;
    int rc = 0;
    pthread_mutex_lock(&q->m);
    if (timeout_ms == OSAL_WAIT_FOREVER) {
        while (q->count == q->length) {
            wait_cancellable(&q->not_full, &q->m, NULL);
        }
    } else {
        struct timespec deadline;
        deadline_from_now_ms(&deadline, timeout_ms);
        while (q->count == q->length) {
            if (wait_cancellable(&q->not_full, &q->m, &deadline) == ETIMEDOUT) {
                rc = -ETIMEDOUT;
                break;
            }
        }
    }
    if (rc == 0) {
        memcpy(q->buf + (size_t)q->tail * q->item_size, item, q->item_size);
        q->tail = (q->tail + 1) % q->length;
        q->count++;
        pthread_cond_signal(&q->not_empty);
    }
    pthread_mutex_unlock(&q->m);
    task_checkpoint();
    return rc;
}

int osal_queue_send_front(osal_queue_t queue, const void *item, uint32_t timeout_ms)
{
    if (!queue || !item) {
        return -EINVAL;
    }
    osal_host_queue_t *q = (osal_host_queue_t *)queue;
    int rc = 0;
    pthread_mutex_lock(&q->m);
    if (timeout_ms == OSAL_WAIT_FOREVER) {
        while (q->count == q->length) {
            wait_cancellable(&q->not_full, &q->m, NULL);
        }
    } else {
        struct timespec deadline;
        deadline_from_now_ms(&deadline, timeout_ms);
        while (q->count == q->length) {
            if (wait_cancellable(&q->not_full, &q->m, &deadline) == ETIMEDOUT) {
                rc = -ETIMEDOUT;
                break;
            }
        }
    }
    if (rc == 0) {
        q->head = (q->head + q->length - 1) % q->length;
        memcpy(q->buf + (size_t)q->head * q->item_size, item, q->item_size);
        q->count++;
        pthread_cond_signal(&q->not_empty);
    }
    pthread_mutex_unlock(&q->m);
    task_checkpoint();
    return rc;
}

int osal_queue_send_from_isr(osal_queue_t queue, const void *item,
                             bool *higher_prio_task_woken)
{
    if (higher_prio_task_woken) {
        *higher_prio_task_woken = false;
    }
    return osal_queue_send(queue, item, 0);
}

int osal_queue_receive(osal_queue_t queue, void *out_item, uint32_t timeout_ms)
{
    if (!queue || !out_item) {
        return -EINVAL;
    }
    osal_host_queue_t *q = (osal_host_queue_t *)queue;
    int rc = 0;
    pthread_mutex_lock(&q->m);
    if (timeout_ms == OSAL_WAIT_FOREVER) {
        while (q->count == 0) {
            wait_cancellable(&q->not_empty, &q->m, NULL);
        }
    } else {
        struct timespec deadline;
        deadline_from_now_ms(&deadline, timeout_ms);
        while (q->count == 0) {
            if (wait_cancellable(&q->not_empty, &q->m, &deadline) == ETIMEDOUT) {
                rc = -ETIMEDOUT;
                break;
            }
        }
    }
    if (rc == 0) {
        memcpy(out_item, q->buf + (size_t)q->head * q->item_size, q->item_size);
        q->head = (q->head + 1) % q->length;
        q->count--;
        pthread_cond_signal(&q->not_full);
    }
    pthread_mutex_unlock(&q->m);
    task_checkpoint();
    return rc;
}

uint32_t osal_queue_count(osal_queue_t queue)
{
    if (!queue) {
        return 0;
    }
    osal_host_queue_t *q = (osal_host_queue_t *)queue;
    pthread_mutex_lock(&q->m);
    uint32_t n = q->count;
    pthread_mutex_unlock(&q->m);
    return n;
}

void osal_queue_destroy(osal_queue_t queue)
{
    if (queue) {
        osal_host_queue_t *q = (osal_host_queue_t *)queue;
        pthread_cond_destroy(&q->not_full);
        pthread_cond_destroy(&q->not_empty);
        pthread_mutex_destroy(&q->m);
        free(q->buf);
        free(q);
    }
}

/* --- Recursive mutexes ----------------------------------------------------- */

osal_rmutex_t osal_rmutex_create(void)
{
    pthread_mutexattr_t attr;
    pthread_mutex_t *m = malloc(sizeof(*m));
    if (!m) {
        return NULL;
    }
    pthread_mutexattr_init(&attr);
    pthread_mutexattr_settype(&attr, PTHREAD_MUTEX_RECURSIVE);
    int rc = pthread_mutex_init(m, &attr);
    pthread_mutexattr_destroy(&attr);
    if (rc != 0) {
        free(m);
        return NULL;
    }
    return (osal_rmutex_t)m;
}

int osal_rmutex_lock(osal_rmutex_t mutex, uint32_t timeout_ms)
{
    if (!mutex) {
        return -EINVAL;
    }
    pthread_mutex_t *m = (pthread_mutex_t *)mutex;
    if (timeout_ms == OSAL_WAIT_FOREVER) {
        return pthread_mutex_lock(m) == 0 ? 0 : -EBUSY;
    }
    struct timespec deadline;
    deadline_from_now_ms(&deadline, timeout_ms);
    return pthread_mutex_timedlock(m, &deadline) == 0 ? 0 : -ETIMEDOUT;
}

int osal_rmutex_unlock(osal_rmutex_t mutex)
{
    if (!mutex) {
        return -EINVAL;
    }
    return pthread_mutex_unlock((pthread_mutex_t *)mutex) == 0 ? 0 : -EPERM;
}

void osal_rmutex_destroy(osal_rmutex_t mutex)
{
    osal_mutex_destroy(mutex);
}

/* --- Event groups ----------------------------------------------------------- */

typedef struct {
    pthread_mutex_t m;
    pthread_cond_t  cv;
    uint32_t        bits;
} osal_host_evgrp_t;

osal_evgrp_t osal_evgrp_create(void)
{
    osal_host_evgrp_t *g = calloc(1, sizeof(*g));
    if (!g) {
        return NULL;
    }
    if (pthread_mutex_init(&g->m, NULL) != 0) {
        free(g);
        return NULL;
    }
    if (pthread_cond_init(&g->cv, NULL) != 0) {
        pthread_mutex_destroy(&g->m);
        free(g);
        return NULL;
    }
    return (osal_evgrp_t)g;
}

void osal_evgrp_destroy(osal_evgrp_t group)
{
    if (group) {
        osal_host_evgrp_t *g = (osal_host_evgrp_t *)group;
        pthread_cond_destroy(&g->cv);
        pthread_mutex_destroy(&g->m);
        free(g);
    }
}

int osal_evgrp_set(osal_evgrp_t group, uint32_t bits)
{
    if (!group || (bits & ~OSAL_EVGRP_BITS)) {
        return -EINVAL;
    }
    osal_host_evgrp_t *g = (osal_host_evgrp_t *)group;
    pthread_mutex_lock(&g->m);
    g->bits |= bits;
    pthread_cond_broadcast(&g->cv);
    pthread_mutex_unlock(&g->m);
    return 0;
}

int osal_evgrp_set_from_isr(osal_evgrp_t group, uint32_t bits, bool *higher_prio_task_woken)
{
    if (higher_prio_task_woken) {
        *higher_prio_task_woken = false;
    }
    return osal_evgrp_set(group, bits);
}

int osal_evgrp_clear(osal_evgrp_t group, uint32_t bits)
{
    if (!group || (bits & ~OSAL_EVGRP_BITS)) {
        return -EINVAL;
    }
    osal_host_evgrp_t *g = (osal_host_evgrp_t *)group;
    pthread_mutex_lock(&g->m);
    g->bits &= ~bits;
    pthread_mutex_unlock(&g->m);
    return 0;
}

int osal_evgrp_get(osal_evgrp_t group, uint32_t *out_bits)
{
    if (!group || !out_bits) {
        return -EINVAL;
    }
    osal_host_evgrp_t *g = (osal_host_evgrp_t *)group;
    pthread_mutex_lock(&g->m);
    *out_bits = g->bits;
    pthread_mutex_unlock(&g->m);
    return 0;
}

static bool evgrp_met(uint32_t have, uint32_t want, bool wait_all)
{
    return wait_all ? (have & want) == want : (have & want) != 0;
}

int osal_evgrp_wait(osal_evgrp_t group, uint32_t bits, bool clear_on_exit,
                    bool wait_all, uint32_t timeout_ms, uint32_t *out_bits)
{
    if (!group || bits == 0 || (bits & ~OSAL_EVGRP_BITS)) {
        return -EINVAL;
    }
    osal_host_evgrp_t *g = (osal_host_evgrp_t *)group;
    int rc = 0;
    pthread_mutex_lock(&g->m);
    if (timeout_ms == OSAL_WAIT_FOREVER) {
        while (!evgrp_met(g->bits, bits, wait_all)) {
            wait_cancellable(&g->cv, &g->m, NULL);
        }
    } else {
        struct timespec deadline;
        deadline_from_now_ms(&deadline, timeout_ms);
        while (!evgrp_met(g->bits, bits, wait_all)) {
            if (wait_cancellable(&g->cv, &g->m, &deadline) == ETIMEDOUT) {
                rc = evgrp_met(g->bits, bits, wait_all) ? 0 : -ETIMEDOUT;
                break;
            }
        }
    }
    if (out_bits) {
        *out_bits = g->bits;
    }
    if (rc == 0 && clear_on_exit) {
        g->bits &= ~bits;
    }
    pthread_mutex_unlock(&g->m);
    task_checkpoint();
    return rc;
}

/* --- Microsecond timer -------------------------------------------------------
 * One thread per arming: it sleeps on a condition variable until the deadline
 * and runs the callback unless a stop or a re-arm got there first; a periodic
 * one moves the deadline and sleeps again. */

typedef struct {
    pthread_mutex_t m;
    pthread_cond_t  cv;
    osal_timer_cb_t cb;
    void           *arg;
    struct timespec deadline;
    uint32_t        period_us;   /* 0 = once */
    uint32_t        generation;
    bool            armed;
    bool            have_thread;
    pthread_t       thread;
} osal_host_utimer_t;

typedef struct {
    osal_host_utimer_t *t;
    uint32_t            generation;
} utimer_run_t;

/* Set when the callback stops, re-arms or destroys its own timer: this thread is then done with it. */
static _Thread_local bool t_utimer_gone;

static void deadline_add_us(struct timespec *d, uint64_t us)
{
    d->tv_sec  += (time_t)(us / 1000000u);
    d->tv_nsec += (long)(us % 1000000u) * 1000L;
    if (d->tv_nsec >= 1000000000L) {
        d->tv_sec  += 1;
        d->tv_nsec -= 1000000000L;
    }
}

static void *utimer_thread(void *raw)
{
    utimer_run_t run = *(utimer_run_t *)raw;
    free(raw);
    osal_host_utimer_t *t = run.t;
    bool again;

    do {
        bool fire = false;
        again = false;
        pthread_mutex_lock(&t->m);
        while (t->armed && t->generation == run.generation) {
            if (pthread_cond_timedwait(&t->cv, &t->m, &t->deadline) == ETIMEDOUT) {
                if (t->armed && t->generation == run.generation) {
                    fire  = true;
                    again = t->period_us != 0;
                    if (again) deadline_add_us(&t->deadline, t->period_us);
                    else t->armed = false;
                }
                break;
            }
        }
        osal_timer_cb_t cb = t->cb;
        void *arg = t->arg;
        pthread_mutex_unlock(&t->m);
        if (fire) {
            t_utimer_gone = false;
            cb(arg);
            again = again && !t_utimer_gone;
        }
    } while (again);
    return NULL;
}

osal_utimer_t osal_utimer_create(const char *name, osal_timer_cb_t cb, void *arg)
{
    (void)name;
    if (!cb) {
        return NULL;
    }
    osal_host_utimer_t *t = calloc(1, sizeof(*t));
    if (!t) {
        return NULL;
    }
    pthread_condattr_t attr;
    pthread_condattr_init(&attr);
    pthread_condattr_setclock(&attr, CLOCK_MONOTONIC);
    int rc = pthread_cond_init(&t->cv, &attr);
    pthread_condattr_destroy(&attr);
    if (rc != 0) {
        free(t);
        return NULL;
    }
    if (pthread_mutex_init(&t->m, NULL) != 0) {
        pthread_cond_destroy(&t->cv);
        free(t);
        return NULL;
    }
    t->cb  = cb;
    t->arg = arg;
    return t;
}

static void utimer_reap(osal_host_utimer_t *t)
{
    if (!t->have_thread) {
        return;
    }
    t->have_thread = false;
    if (pthread_equal(t->thread, pthread_self())) {
        pthread_detach(t->thread);
        t_utimer_gone = true;
    } else {
        pthread_join(t->thread, NULL);
    }
}

int osal_utimer_stop(osal_utimer_t timer)
{
    if (!timer) {
        return -EINVAL;
    }
    osal_host_utimer_t *t = (osal_host_utimer_t *)timer;
    pthread_mutex_lock(&t->m);
    t->armed = false;
    t->generation++;
    pthread_cond_broadcast(&t->cv);
    pthread_mutex_unlock(&t->m);
    utimer_reap(t);
    return 0;
}

static int utimer_start(osal_utimer_t timer, uint64_t delay_us, uint32_t period_us)
{
    if (!timer) {
        return -EINVAL;
    }
    osal_host_utimer_t *t = (osal_host_utimer_t *)timer;
    osal_utimer_stop(t);

    utimer_run_t *run = malloc(sizeof(*run));
    if (!run) {
        return -ENOMEM;
    }
    pthread_mutex_lock(&t->m);
    clock_gettime(CLOCK_MONOTONIC, &t->deadline);
    deadline_add_us(&t->deadline, delay_us);
    t->period_us = period_us;
    t->armed = true;
    run->t = t;
    run->generation = t->generation;
    int rc = pthread_create(&t->thread, NULL, utimer_thread, run);
    if (rc != 0) {
        t->armed = false;
        free(run);
    } else {
        t->have_thread = true;
    }
    pthread_mutex_unlock(&t->m);
    return rc == 0 ? 0 : -EAGAIN;
}

int osal_utimer_start_once(osal_utimer_t timer, uint64_t delay_us)
{
    return utimer_start(timer, delay_us, 0);
}

int osal_utimer_start_periodic(osal_utimer_t timer, uint32_t period_us)
{
    return period_us == 0 ? -EINVAL : utimer_start(timer, period_us, period_us);
}

void osal_utimer_destroy(osal_utimer_t timer)
{
    if (timer) {
        osal_host_utimer_t *t = (osal_host_utimer_t *)timer;
        osal_utimer_stop(t);
        pthread_cond_destroy(&t->cv);
        pthread_mutex_destroy(&t->m);
        free(t);
    }
}

/* --- Per-task semaphore, scheduler facts ------------------------------------ */

static pthread_key_t  g_task_sem_key;
static pthread_once_t g_task_sem_once = PTHREAD_ONCE_INIT;
static bool           g_task_sem_key_ok;

static atomic_uint g_task_sem_released;

/* Test seam for the conformance runner: how many per-task semaphores a dying
 * task's destructor has released. */
unsigned osal_host_task_sem_released(void)
{
    return atomic_load(&g_task_sem_released);
}

static void task_sem_free(void *sem)
{
    osal_sem_destroy(sem);
    atomic_fetch_add(&g_task_sem_released, 1);
}

static void task_sem_key_init(void)
{
    g_task_sem_key_ok = (pthread_key_create(&g_task_sem_key, task_sem_free) == 0);
}

osal_sem_t osal_task_sem(void)
{
    pthread_once(&g_task_sem_once, task_sem_key_init);
    if (!g_task_sem_key_ok) {
        return NULL;
    }
    osal_sem_t sem = pthread_getspecific(g_task_sem_key);
    if (!sem) {
        sem = osal_sem_create_binary();
        if (sem && pthread_setspecific(g_task_sem_key, sem) != 0) {
            osal_sem_destroy(sem);
            sem = NULL;
        }
    }
    return sem;
}

bool osal_in_isr(void)
{
    return false;
}

/* The host scheduler tick is one millisecond. */
uint32_t osal_ms_to_ticks(uint32_t ms)
{
    return ms;
}

uint32_t osal_ticks_to_ms(uint32_t ticks)
{
    return ticks;
}

uint32_t osal_max_priority(void)
{
    return 24;
}

uint32_t osal_core_count(void)
{
    return 1;
}

int osal_thread_place_next(int prio, int core)
{
    (void)prio;
    (void)core;
    return 0;
}

void osal_thread_place_clear(void)
{
}

static void (*g_idle_hook)(void);

int osal_idle_hook_register(void (*hook)(void))
{
    if (g_idle_hook) return -EBUSY;
    g_idle_hook = hook;
    return 0;
}

/* --- Critical sections -----------------------------------------------------
 * One process-global recursive mutex stands in for every portMUX spinlock. */

static pthread_mutex_t g_critical;
static pthread_once_t  g_critical_once = PTHREAD_ONCE_INIT;

static void g_critical_init(void)
{
    pthread_mutexattr_t attr;
    pthread_mutexattr_init(&attr);
    pthread_mutexattr_settype(&attr, PTHREAD_MUTEX_RECURSIVE);
    pthread_mutex_init(&g_critical, &attr);
    pthread_mutexattr_destroy(&attr);
}

void osal_critical_enter(osal_spinlock_t *lock)
{
    (void)lock;
    pthread_once(&g_critical_once, g_critical_init);
    pthread_mutex_lock(&g_critical);
}

void osal_critical_exit(osal_spinlock_t *lock)
{
    (void)lock;
    pthread_mutex_unlock(&g_critical);
}

void osal_critical_enter_safe(osal_spinlock_t *lock) { osal_critical_enter(lock); }
void osal_critical_exit_safe(osal_spinlock_t *lock)  { osal_critical_exit(lock); }
void osal_critical_enter_isr(osal_spinlock_t *lock) { osal_critical_enter(lock); }
void osal_critical_exit_isr(osal_spinlock_t *lock)  { osal_critical_exit(lock); }

/* --- Panic print ----------------------------------------------------------- */

void osal_panic_print(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    vfprintf(stderr, fmt, ap);
    va_end(ap);
}

#endif /* !ESP_PLATFORM */
