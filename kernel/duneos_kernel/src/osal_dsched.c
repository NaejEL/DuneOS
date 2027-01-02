/*
 * osal_dsched.c — the OSAL over DuneOS's scheduler (ADR 050, ADR 086).
 * The port gives duneos/osal_backend.h: static storage types, critical sections, delays, osal_mem_*.
 */
#include "duneos/osal.h"
#include "duneos/dsched.h"

#include <errno.h>

#ifndef OSAL_DSCHED_SERVICE_STACK
#define OSAL_DSCHED_SERVICE_STACK  8192u
#endif
/* A backend whose tasks carry a record of their own sets it up here, before the task can run, and may keep a copy of
 * the name. */
#ifndef OSAL_DSCHED_TASK_SETUP
#define OSAL_DSCHED_TASK_SETUP(tcb, name) ((tcb)->local = (osal_task_local_t){ 0 }, (name))
#endif

static uint64_t ms_to_us(uint32_t ms)
{
    return ms == OSAL_WAIT_FOREVER ? DSCHED_FOREVER : (uint64_t)ms * 1000u;
}

static int to_errno(int r)
{
    switch (-r) {
    case 0:                  return 0;
    case DSCHED_EPERM:       return -EPERM;
    case DSCHED_EBUSY:       return -EBUSY;
    case DSCHED_EDEADLK:     return -EDEADLK;
    case DSCHED_EOVERFLOW:   return -EOVERFLOW;
    case DSCHED_ETIMEDOUT:   return -ETIMEDOUT;
    default:                 return -EINVAL;
    }
}

/* --- Hooks of the core ----------------------------------------------------- */

static osal_stack_overflow_fn s_overflow_handler;
static void (*s_idle_hook)(void);
static volatile unsigned s_task_sem_released;
static void (*s_task_end)(osal_task_t);

void osal_set_task_end_hook(void (*fn)(osal_task_t task))
{
    s_task_end = fn;
}

static void task_end(dsched_task_t *t)
{
    if (s_task_end != NULL) {
        s_task_end((osal_task_t)t);
    }
    osal_sem_t sem = t->user;
    if (sem != NULL) {
        t->user = NULL;
        osal_sem_destroy(sem);
        s_task_sem_released++;
    }
}

static void task_dead(dsched_task_t *t)
{
    osal_static_tcb_t *tcb = (osal_static_tcb_t *)t;
    /* [C16] A task that the stack check ended never ran its own delete. A semaphore that a delete released is
     * already gone from `user`. */
    task_end(t);
    if (tcb->owned) {
        osal_mem_free(t->stack_base);
        osal_mem_free(tcb);
    }
}

static bool stack_overflow(dsched_task_t *t)
{
    osal_stack_overflow_fn fn = s_overflow_handler;
    return fn != NULL && fn((osal_task_t)t, t->name);
}

static void idle_pass(void)
{
    void (*hook)(void) = s_idle_hook;
    if (hook != NULL) {
        hook();
    }
}

static const dsched_hooks_t s_hooks = {
    .task_dead = task_dead,
    .stack_overflow = stack_overflow,
    .idle = idle_pass,
};

static osal_static_tcb_t s_service_task;
static _Alignas(16) uint8_t s_service_stack[OSAL_DSCHED_SERVICE_STACK];

/* The port calls dsched_init(osal_dsched_hooks()), then osal_dsched_start() once, before its cores run. */
const dsched_hooks_t *osal_dsched_hooks(void)
{
    return &s_hooks;
}

int osal_dsched_start(void)
{
    return to_errno(dsched_service_start(&s_service_task.t, s_service_stack, sizeof s_service_stack, "timer"));
}

/* The conformance runner's probes. */
unsigned osal_dsched_task_sem_released(void)
{
    return s_task_sem_released;
}

bool osal_dsched_stack_overflow_dispatch(osal_task_t task, const char *name)
{
    osal_stack_overflow_fn fn = s_overflow_handler;
    return fn != NULL && fn(task, name);
}

/* --- Tasks ----------------------------------------------------------------- */

static int task_start(const osal_task_config_t *cfg, osal_static_tcb_t *tcb, void *stack, bool owned,
                      osal_task_t *out_handle)
{
    uint32_t prio = cfg->priority > osal_max_priority() ? osal_max_priority() : cfg->priority;
    tcb->owned = owned ? 1u : 0u;
    dsched_task_cfg_t dc = {
        .name = OSAL_DSCHED_TASK_SETUP(tcb, cfg->name),
        .entry = cfg->func,
        .arg = cfg->arg,
        .stack = stack,
        .stack_size = cfg->stack_size,
        .level = prio == 0u ? DSCHED_LEVEL_ORDINARY : DSCHED_LEVEL_FROM_OSAL(prio),
        .policy = prio == 0u ? DSCHED_ORDINARY : DSCHED_RR,
        .role = DSCHED_ROLE_APP,
        .core = cfg->core_id,
    };
    if (out_handle != NULL) {
        *out_handle = &tcb->t;
    }
    int r = dsched_task_init(&tcb->t, &dc);
    if (r != 0 && out_handle != NULL) {
        *out_handle = NULL;
    }
    return to_errno(r);
}

int osal_task_create_static(const osal_task_config_t *cfg, osal_task_t *out_handle)
{
    if (cfg == NULL || cfg->func == NULL) {
        return -EINVAL;
    }
    if (cfg->static_stack != NULL) {
        if (cfg->static_tcb == NULL) {
            return -EINVAL;
        }
        return task_start(cfg, cfg->static_tcb, cfg->static_stack, false, out_handle);
    }
    return osal_task_create(cfg, out_handle);
}

int osal_task_create(const osal_task_config_t *cfg, osal_task_t *out_handle)
{
    if (cfg == NULL || cfg->func == NULL) {
        return -EINVAL;
    }
    const uint32_t cls = cfg->use_psram_stack ? OSAL_MEM_EXTERNAL : OSAL_MEM_INTERNAL;
    osal_static_tcb_t *tcb = osal_mem_alloc(sizeof *tcb, cls);
    void *stack = osal_mem_aligned_alloc(DSCHED_STACK_ALIGN, cfg->stack_size, cls);
    if (tcb == NULL || stack == NULL) {
        osal_mem_free(tcb);
        osal_mem_free(stack);
        return -ENOMEM;
    }
    int r = task_start(cfg, tcb, stack, true, out_handle);
    if (r != 0) {
        osal_mem_free(tcb);
        osal_mem_free(stack);
    }
    return r;
}

void osal_task_delete(osal_task_t handle)
{
    dsched_task_t *self = dsched_current();
    dsched_task_t *t = handle;
    if (t == NULL || t == self) {
        /* [C16] the destructor runs in the ending task */
        task_end(self);
        dsched_task_exit();
    }
    osal_static_tcb_t *tcb = (osal_static_tcb_t *)t;
    /* Read before the delete: once it has refused, an owned block is the reaper's, and it may free it at any time. */
    const bool owned = tcb->owned != 0u;
    if (dsched_task_delete(t) != 0) {
        /* [C2] The victim was already ending itself or being deleted. A TCB and stack the caller owns are
         * the caller's again only once the reaper has let go of them; an owned one is the reaper's to free. */
        if (!owned) {
            dsched_task_wait_dead(t);
        }
        return;
    }
    task_end(t);
    if (owned) {
        osal_mem_free(t->stack_base);
        osal_mem_free(tcb);
    }
}

void osal_task_suspend(osal_task_t handle)
{
    dsched_task_t *t = handle;
    dsched_task_suspend(t == dsched_current() ? NULL : t);
}

void osal_task_resume(osal_task_t handle)
{
    if (handle != NULL) {
        dsched_task_resume(handle);
    }
}

void osal_set_stack_overflow_handler(osal_stack_overflow_fn fn)
{
    s_overflow_handler = fn;
}

/* --- Timers ---------------------------------------------------------------- */

/* The scheduler's reload period is 32 bits of microseconds, 71 minutes. A longer auto-reload period is a
 * one-shot that its callback starts again, so it repeats a little later than every period. */
#define NATIVE_PERIOD_MAX_US UINT32_MAX

static void long_period_cb(void *arg)
{
    osal_static_timer_t *t = arg;
    t->user_cb(t->user_arg);
    dsched_timer_start(&t->tm, t->period_us, 0);
}

static void timer_setup(osal_static_timer_t *t, uint32_t period_ms, bool auto_reload,
                        osal_timer_cb_t cb, void *arg)
{
    t->period_us = (uint64_t)period_ms * 1000u;
    t->reload = auto_reload ? 1u : 0u;
    t->user_cb = cb;
    t->user_arg = arg;
    if (t->reload != 0u && t->period_us > NATIVE_PERIOD_MAX_US) {
        dsched_timer_init(&t->tm, long_period_cb, t);
    } else {
        dsched_timer_init(&t->tm, cb, arg);
    }
}

osal_timer_t osal_timer_create(const char *name, uint32_t period_ms, bool auto_reload,
                               osal_timer_cb_t cb, void *arg)
{
    (void)name;
    if (cb == NULL) {
        return NULL;
    }
    osal_static_timer_t *t = osal_mem_alloc(sizeof *t, OSAL_MEM_INTERNAL);
    if (t != NULL) {
        timer_setup(t, period_ms, auto_reload, cb, arg);
    }
    return t;
}

osal_timer_t osal_timer_create_static(const char *name, uint32_t period_ms, bool auto_reload,
                                      osal_timer_cb_t cb, osal_static_timer_t *storage)
{
    (void)name;
    if (cb == NULL || storage == NULL) {
        return NULL;
    }
    timer_setup(storage, period_ms, auto_reload, cb, NULL);
    return storage;
}

int osal_timer_start(osal_timer_t timer)
{
    osal_static_timer_t *t = timer;
    if (t == NULL) {
        return -EINVAL;
    }
    uint32_t reload = t->reload != 0u && t->period_us != 0u && t->period_us <= NATIVE_PERIOD_MAX_US
                          ? (uint32_t)t->period_us
                          : 0u;
    return to_errno(dsched_timer_start(&t->tm, t->period_us, reload));
}

int osal_timer_start_from_isr(osal_timer_t timer, bool *higher_prio_task_woken)
{
    if (higher_prio_task_woken != NULL) {
        *higher_prio_task_woken = false;
    }
    return osal_timer_start(timer);
}

/* --- Mutexes --------------------------------------------------------------- */

static osal_mutex_t mutex_create(bool recursive)
{
    dsched_mutex_t *m = osal_mem_alloc(sizeof *m, OSAL_MEM_INTERNAL);
    if (m != NULL) {
        dsched_mutex_init(m, recursive);
    }
    return m;
}

osal_mutex_t osal_mutex_create(void)
{
    return mutex_create(false);
}

int osal_mutex_lock(osal_mutex_t mutex)
{
    return mutex == NULL ? -EINVAL : to_errno(dsched_mutex_lock(mutex, DSCHED_FOREVER));
}

int osal_mutex_trylock(osal_mutex_t mutex)
{
    return mutex == NULL ? -EINVAL : to_errno(dsched_mutex_lock(mutex, 0));
}

int osal_mutex_unlock(osal_mutex_t mutex)
{
    return mutex == NULL ? -EINVAL : to_errno(dsched_mutex_unlock(mutex));
}

static int mutex_lock_timeout(dsched_mutex_t *m, uint32_t timeout_ms)
{
    if (m == NULL) {
        return -EINVAL;
    }
    int r = to_errno(dsched_mutex_lock(m, ms_to_us(timeout_ms)));
    return r == -EBUSY ? -ETIMEDOUT : r;
}

int osal_mutex_lock_timeout(osal_mutex_t mutex, uint32_t timeout_ms)
{
    return mutex_lock_timeout(mutex, timeout_ms);
}

void osal_mutex_destroy(osal_mutex_t mutex)
{
    if (mutex != NULL) {
        dsched_mutex_deinit(mutex);
        osal_mem_free(mutex);
    }
}

osal_rmutex_t osal_rmutex_create(void)
{
    return mutex_create(true);
}

int osal_rmutex_lock(osal_rmutex_t mutex, uint32_t timeout_ms)
{
    return mutex_lock_timeout(mutex, timeout_ms);
}

int osal_rmutex_unlock(osal_rmutex_t mutex)
{
    return mutex == NULL ? -EINVAL : to_errno(dsched_mutex_unlock(mutex));
}

void osal_rmutex_destroy(osal_rmutex_t mutex)
{
    osal_mutex_destroy(mutex);
}

/* --- Semaphores ------------------------------------------------------------ */

osal_sem_t osal_sem_create_binary(void)
{
    return osal_sem_create_counting(1, 0);
}

osal_sem_t osal_sem_create_counting(uint32_t max_count, uint32_t initial_count)
{
    dsched_sem_t *s = osal_mem_alloc(sizeof *s, OSAL_MEM_INTERNAL);
    if (s != NULL) {
        dsched_sem_init(s, max_count, initial_count);
    }
    return s;
}

osal_sem_t osal_sem_create_binary_static(osal_static_sem_t *storage)
{
    if (storage == NULL) {
        return NULL;
    }
    dsched_sem_init(&storage->sem, 1, 0);
    return &storage->sem;
}

int osal_sem_take(osal_sem_t sem, uint32_t timeout_ms)
{
    return sem == NULL ? -EINVAL : to_errno(dsched_sem_take(sem, ms_to_us(timeout_ms)));
}

int osal_sem_give(osal_sem_t sem)
{
    return sem == NULL ? -EINVAL : to_errno(dsched_sem_give(sem, NULL));
}

int osal_sem_give_from_isr(osal_sem_t sem, bool *higher_prio_task_woken)
{
    if (sem == NULL) {
        return -EINVAL;
    }
    bool woke = false;
    int r = dsched_sem_give(sem, &woke);
    if (higher_prio_task_woken != NULL) {
        *higher_prio_task_woken = woke;
    }
    return to_errno(r);
}

void osal_sem_destroy(osal_sem_t sem)
{
    if (sem != NULL) {
        dsched_sem_deinit(sem);
        osal_mem_free(sem);
    }
}

/* --- Queues ---------------------------------------------------------------- */

osal_queue_t osal_queue_create(uint32_t length, uint32_t item_size)
{
    if (length == 0u || length > UINT16_MAX || item_size > UINT16_MAX) {
        return NULL;
    }
    dsched_queue_t *q = osal_mem_alloc(sizeof *q + (size_t)length * item_size, OSAL_MEM_INTERNAL);
    if (q != NULL && dsched_queue_init(q, (uint8_t *)(q + 1), item_size, length) != 0) {
        osal_mem_free(q);
        return NULL;
    }
    return q;
}

int osal_queue_send(osal_queue_t queue, const void *item, uint32_t timeout_ms)
{
    return queue == NULL ? -EINVAL
                         : to_errno(dsched_queue_send(queue, item, false, ms_to_us(timeout_ms), NULL));
}

int osal_queue_send_front(osal_queue_t queue, const void *item, uint32_t timeout_ms)
{
    return queue == NULL || item == NULL
               ? -EINVAL
               : to_errno(dsched_queue_send(queue, item, true, ms_to_us(timeout_ms), NULL));
}

int osal_queue_send_from_isr(osal_queue_t queue, const void *item, bool *higher_prio_task_woken)
{
    if (queue == NULL) {
        return -EINVAL;
    }
    bool woke = false;
    int r = to_errno(dsched_queue_send(queue, item, false, 0, &woke));
    if (higher_prio_task_woken != NULL) {
        *higher_prio_task_woken = woke;
    }
    return r == -ETIMEDOUT ? -ENOSPC : r;
}

int osal_queue_receive(osal_queue_t queue, void *out_item, uint32_t timeout_ms)
{
    return queue == NULL ? -EINVAL : to_errno(dsched_queue_receive(queue, out_item, ms_to_us(timeout_ms)));
}

uint32_t osal_queue_count(osal_queue_t queue)
{
    return queue == NULL ? 0 : ((const volatile dsched_queue_t *)queue)->count;
}

void osal_queue_destroy(osal_queue_t queue)
{
    if (queue != NULL) {
        dsched_queue_deinit(queue);
        osal_mem_free(queue);
    }
}

/* --- Event groups ---------------------------------------------------------- */

osal_evgrp_t osal_evgrp_create(void)
{
    dsched_evgrp_t *g = osal_mem_alloc(sizeof *g, OSAL_MEM_INTERNAL);
    if (g != NULL) {
        dsched_evgrp_init(g);
    }
    return g;
}

void osal_evgrp_destroy(osal_evgrp_t group)
{
    if (group != NULL) {
        dsched_evgrp_deinit(group);
        osal_mem_free(group);
    }
}

int osal_evgrp_set(osal_evgrp_t group, uint32_t bits)
{
    return group == NULL ? -EINVAL : to_errno(dsched_evgrp_set(group, bits, NULL));
}

int osal_evgrp_set_from_isr(osal_evgrp_t group, uint32_t bits, bool *higher_prio_task_woken)
{
    if (group == NULL) {
        return -EINVAL;
    }
    bool woke = false;
    int r = dsched_evgrp_set(group, bits, &woke);
    if (higher_prio_task_woken != NULL) {
        *higher_prio_task_woken = woke;
    }
    return to_errno(r);
}

int osal_evgrp_clear(osal_evgrp_t group, uint32_t bits)
{
    return group == NULL ? -EINVAL : to_errno(dsched_evgrp_clear(group, bits));
}

int osal_evgrp_get(osal_evgrp_t group, uint32_t *out_bits)
{
    if (group == NULL || out_bits == NULL) {
        return -EINVAL;
    }
    *out_bits = dsched_evgrp_get(group);
    return 0;
}

int osal_evgrp_wait(osal_evgrp_t group, uint32_t bits, bool clear_on_exit, bool wait_all,
                    uint32_t timeout_ms, uint32_t *out_bits)
{
    return group == NULL ? -EINVAL
                         : to_errno(dsched_evgrp_wait(group, bits, clear_on_exit, wait_all,
                                                      ms_to_us(timeout_ms), out_bits));
}

/* --- Microsecond one-shot timer -------------------------------------------- */

osal_utimer_t osal_utimer_create(const char *name, osal_timer_cb_t cb, void *arg)
{
    (void)name;
    if (cb == NULL) {
        return NULL;
    }
    dsched_timer_t *t = osal_mem_alloc(sizeof *t, OSAL_MEM_INTERNAL);
    if (t != NULL) {
        dsched_timer_init(t, cb, arg);
    }
    return t;
}

int osal_utimer_start_once(osal_utimer_t timer, uint64_t delay_us)
{
    return timer == NULL ? -EINVAL : to_errno(dsched_timer_start(timer, delay_us, 0));
}

/* -EBUSY: the timer service had already taken this expiry, so the callback runs or is about to, and
 * the caller may wait for it. 0 means it will not start (again). */
int osal_utimer_start_periodic(osal_utimer_t timer, uint32_t period_us)
{
    return timer == NULL || period_us == 0 ? -EINVAL
                                           : to_errno(dsched_timer_start(timer, period_us, period_us));
}

int osal_utimer_stop(osal_utimer_t timer)
{
    return timer == NULL ? -EINVAL : to_errno(dsched_timer_stop(timer));
}

/* A callback that has begun finishes before the storage goes, as FreeRTOS orders the delete behind it; a
 * timer freed by its own callback has nothing to wait for. */
void osal_utimer_destroy(osal_utimer_t timer)
{
    if (timer == NULL) {
        return;
    }
    while (dsched_timer_stop(timer) == -DSCHED_EBUSY) {
        osal_delay_ms(1);
    }
    osal_mem_free(timer);
}

/* --- Per-task semaphore, scheduler facts ----------------------------------- */

osal_sem_t osal_task_sem(void)
{
    dsched_task_t *t = dsched_current();
    if (t == NULL) {
        return NULL;
    }
    if (t->user == NULL) {
        t->user = osal_sem_create_binary();
    }
    return t->user;
}

bool osal_in_isr(void)
{
    return dsched_port_in_irq();
}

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
    return DSCHED_LEVEL_SERVICE_MAX - 1u;
}

uint32_t osal_core_count(void)
{
    return OSAL_NUM_CORES;
}

/* Kept with the calling task; pthread_create (duneos_posix) starts the thread there. */
int osal_thread_place_next(int prio, int core)
{
    osal_task_local_t *l = osal_task_local(osal_task_current());
    if (l == NULL || prio < 0 || (uint32_t)prio > osal_max_priority() || core < OSAL_CORE_ANY ||
        core >= (int)OSAL_NUM_CORES) {
        return -EINVAL;
    }
    l->place_prio = (uint8_t)prio;
    l->place_core = (uint8_t)(core + 1);
    return 0;
}

void osal_thread_place_clear(void)
{
    (void)osal_thread_place_next(0, OSAL_CORE_ANY);
}

int osal_idle_hook_register(void (*hook)(void))
{
    if (s_idle_hook != NULL) {
        return -EBUSY;
    }
    s_idle_hook = hook;
    return 0;
}
