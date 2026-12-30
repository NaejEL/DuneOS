/*
 * duneos/osal_backend.h — osal.h's backend header for osal_dsched.c in the host conformance run
 * (SPEC-SCHED-01): the types of the static storage, and the hot-path wrappers over the scheduler
 * core and its port. A chip port of this backend writes the same wrappers over its own critical
 * sections; the PC port gives a spin lock owned by one core at a time and interrupts that nest.
 */
#pragma once

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdio.h>

#include "duneos/dsched.h"

#define OSAL_BACKEND_DSCHED 1

#define OSAL_NUM_CORES DSCHED_NUM_CORES

/* _owner is the owning core + 1 and is the only word other cores read. */
typedef struct {
    uint32_t     _owner;
    uint32_t     _count;
    dsched_irq_t _saved;
} osal_spinlock_t;
#define OSAL_SPINLOCK_INIT { 0u, 0u, 0u }

#ifdef OSAL_DSCHED_FREERTOS   /* the FreeRTOS adapter of the ESP-IDF images, tested over this port */
#include "duneos/rtos_local.h"
#define OSAL_DSCHED_TASK_SETUP(tcb, name) osal_task_local_init(&(tcb)->local, (name))
#else
typedef struct {
    int   err;
    void *keys;
    void *thread;
    uint8_t place_prio;    /* osal_thread_place_next: 0 for the default */
    uint8_t place_core;    /* the core + 1, 0 for any */
} osal_task_local_t;
#endif

typedef struct {
    dsched_task_t     t;
    uint8_t           owned;
    osal_task_local_t local;
} osal_static_tcb_t;

void osal_set_task_end_hook(void (*fn)(osal_task_t task));

typedef struct { dsched_sem_t sem; } osal_static_sem_t;

typedef struct {
    dsched_timer_t tm;
    uint64_t       period_us;
    void         (*user_cb)(void *);
    void          *user_arg;
    uint8_t        reload;
} osal_static_timer_t;

/* Probes the conformance runner uses; defined by osal_dsched.c. */
const dsched_hooks_t *osal_dsched_hooks(void);
int      osal_dsched_start(void);
unsigned osal_dsched_task_sem_released(void);
bool     osal_dsched_stack_overflow_dispatch(osal_task_t task, const char *name);

static inline void osal_task_yield(void) { dsched_yield(); }

static inline osal_task_t osal_task_current(void) { return dsched_current(); }

static inline osal_task_local_t *osal_task_local(osal_task_t handle)
{
    dsched_task_t *t = handle;
    return t != NULL && t->base != DSCHED_LEVEL_IDLE ? &((osal_static_tcb_t *)t)->local : NULL;
}

static inline const dsched_task_t *osal_dsched_task_or_self(osal_task_t handle)
{
    return handle != NULL ? (const dsched_task_t *)handle : dsched_current();
}

/* NULL for an idle task, which is the scheduler's own and has no such record, and for no task. */
static inline osal_task_local_t *osal_task_local(osal_task_t handle)
{
    dsched_task_t *t = handle;
    return t != NULL && t->base != DSCHED_LEVEL_IDLE ? &((osal_static_tcb_t *)t)->local : NULL;
}

static inline const char *osal_task_name(osal_task_t handle)
{
    const dsched_task_t *t = osal_dsched_task_or_self(handle);
    return t != NULL ? t->name : NULL;
}

static inline uint32_t osal_task_stack_high_water(osal_task_t handle)
{
    const dsched_task_t *t = osal_dsched_task_or_self(handle);
    return t != NULL ? dsched_task_stack_free(t) : UINT32_MAX;
}

static inline uintptr_t osal_task_stack_start(osal_task_t handle)
{
    const dsched_task_t *t = osal_dsched_task_or_self(handle);
    return t != NULL ? (uintptr_t)t->stack_base : 0u;
}
#define OSAL_STACK_GROWTH (-1)

static inline int osal_core_id(void)
{
    dsched_irq_t s = dsched_port_irq_off();
    int c = (int)dsched_port_core_id();
    dsched_port_irq_restore(s);
    return c;
}

/* A wake made in an interrupt already asked its core to switch when the handler returns. */
static inline void osal_yield_from_isr(bool woken) { (void)woken; }

static inline void osal_delay_ms(uint32_t ms)
{
    if (ms == 0u) {
        dsched_yield();
    } else {
        dsched_sleep_us((uint64_t)ms * 1000u);
    }
}

static inline uint32_t osal_uptime_ms(void) { return (uint32_t)(dsched_now_us() / 1000u); }

static inline void osal_critical_enter(osal_spinlock_t *lock)
{
    dsched_irq_t s = dsched_port_irq_off();
#if DSCHED_NUM_CORES > 1
    uint32_t me = dsched_port_core_id() + 1u;
    if (__atomic_load_n(&lock->_owner, __ATOMIC_RELAXED) == me) {
        lock->_count++;
        dsched_port_irq_restore(s);
        return;
    }
    uint32_t free_owner = 0u;
    while (!__atomic_compare_exchange_n(&lock->_owner, &free_owner, me, false, __ATOMIC_ACQUIRE,
                                        __ATOMIC_RELAXED)) {
        free_owner = 0u;
    }
#else
    if (lock->_count != 0u) {
        lock->_count++;
        dsched_port_irq_restore(s);
        return;
    }
#endif
    lock->_count = 1u;
    lock->_saved = s;
}

static inline void osal_critical_exit(osal_spinlock_t *lock)
{
    if (--lock->_count != 0u) {
        return;
    }
    dsched_irq_t s = lock->_saved;
#if DSCHED_NUM_CORES > 1
    __atomic_store_n(&lock->_owner, 0u, __ATOMIC_RELEASE);
#endif
    dsched_port_irq_restore(s);
}

static inline void osal_critical_enter_isr(osal_spinlock_t *lock) { osal_critical_enter(lock); }
static inline void osal_critical_exit_isr(osal_spinlock_t *lock)  { osal_critical_exit(lock); }
static inline void osal_critical_enter_safe(osal_spinlock_t *lock) { osal_critical_enter(lock); }
static inline void osal_critical_exit_safe(osal_spinlock_t *lock)  { osal_critical_exit(lock); }

#define osal_panic_print(...) fprintf(stderr, __VA_ARGS__)
