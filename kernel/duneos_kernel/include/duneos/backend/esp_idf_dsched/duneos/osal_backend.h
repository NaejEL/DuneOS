/*
 * duneos/osal_backend.h — osal.h's backend header for osal_dsched.c in an ESP-IDF image: the scheduler core, with
 * ESP-IDF's type of spinlock and one nesting count per core for all the critical sections, because the kernel, the
 * drivers and ESP-IDF nest theirs in each other (platform/esp_idf/sched/freertos/rtos_port.c).
 */
#pragma once

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

#include "esp_cpu.h"
#include "esp_rom_sys.h"
#include "spinlock.h"

#include "duneos/dsched.h"
#include "duneos/rtos_local.h"

#define OSAL_BACKEND_DSCHED 1
#define OSAL_BACKEND_DSCHED_ESP_IDF 1

#define OSAL_DSCHED_TASK_SETUP(tcb, name) osal_task_local_init(&(tcb)->local, (name))
/* It replaces two: FreeRTOS's timer task (2048 bytes) and most of what ran in ESP-IDF's timer task (4096). */
#define OSAL_DSCHED_SERVICE_STACK 4096u

#define OSAL_NUM_CORES DSCHED_NUM_CORES

typedef spinlock_t osal_spinlock_t;
#define OSAL_SPINLOCK_INIT SPINLOCK_INITIALIZER
void osal_dsched_critical_enter(osal_spinlock_t *lock);
void osal_dsched_critical_exit(osal_spinlock_t *lock);

typedef struct {
    dsched_task_t     t;
    osal_task_local_t local;
    uint8_t           owned;
} osal_static_tcb_t;

typedef struct { dsched_sem_t sem; } osal_static_sem_t;

typedef struct {
    dsched_timer_t tm;
    uint64_t       period_us;
    void         (*user_cb)(void *);
    void          *user_arg;
    uint8_t        reload;
} osal_static_timer_t;

const dsched_hooks_t *osal_dsched_hooks(void);
int      osal_dsched_start(void);
unsigned osal_dsched_task_sem_released(void);
bool     osal_dsched_stack_overflow_dispatch(osal_task_t task, const char *name);

/* Called when a task ends, in its own context, or by the task that deletes it. */
void osal_set_task_end_hook(void (*fn)(osal_task_t task));

static inline void osal_task_yield(void) { dsched_yield(); }

static inline osal_task_t osal_task_current(void) { return dsched_current(); }

static inline const dsched_task_t *osal_dsched_task_or_self(osal_task_t handle)
{
    return handle != NULL ? (const dsched_task_t *)handle : dsched_current();
}

/* NULL for an idle task, which is the scheduler's own and has no such record, and for no task. */
static inline __attribute__((always_inline)) osal_task_local_t *osal_task_local(osal_task_t handle)
{
    dsched_task_t *t = handle;
    return t != NULL && t->base != DSCHED_LEVEL_IDLE ? &((osal_static_tcb_t *)t)->local : NULL;
}

static inline void osal_sleep_us(uint64_t us) { dsched_sleep_us(us); }

static inline uint32_t osal_sem_count(osal_sem_t sem)
{
    return __atomic_load_n(&((const dsched_sem_t *)sem)->count, __ATOMIC_RELAXED);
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

static inline int osal_core_id(void) { return (int)esp_cpu_get_core_id(); }

/* An interrupt taken while the flash cache is off calls these: a copy left out of line would be in flash. */
#define OSAL_ISR_INLINE static inline __attribute__((always_inline))

/* A wake made in an interrupt already asked its core to switch when the handler returns. */
OSAL_ISR_INLINE void osal_yield_from_isr(bool woken) { (void)woken; }

static inline void osal_delay_ms(uint32_t ms)
{
    if (ms == 0u) {
        dsched_yield();
    } else {
        dsched_sleep_us((uint64_t)ms * 1000u);
    }
}

static inline uint32_t osal_uptime_ms(void) { return (uint32_t)(dsched_now_us() / 1000u); }

OSAL_ISR_INLINE void osal_critical_enter(osal_spinlock_t *lock) { osal_dsched_critical_enter(lock); }
OSAL_ISR_INLINE void osal_critical_exit(osal_spinlock_t *lock) { osal_dsched_critical_exit(lock); }
OSAL_ISR_INLINE void osal_critical_enter_isr(osal_spinlock_t *lock) { osal_dsched_critical_enter(lock); }
OSAL_ISR_INLINE void osal_critical_exit_isr(osal_spinlock_t *lock) { osal_dsched_critical_exit(lock); }
OSAL_ISR_INLINE void osal_critical_enter_safe(osal_spinlock_t *lock) { osal_dsched_critical_enter(lock); }
OSAL_ISR_INLINE void osal_critical_exit_safe(osal_spinlock_t *lock) { osal_dsched_critical_exit(lock); }

#define osal_panic_print(...) esp_rom_printf(__VA_ARGS__)
