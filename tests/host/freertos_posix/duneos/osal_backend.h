/*
 * duneos/osal_backend.h — osal.h's backend header for the host conformance run over
 * upstream FreeRTOS-Kernel's GCC/Posix port: one core, the standard FreeRTOS API
 * only. A single-core port of the standard-API backend (osal_freertos.c) writes
 * the same wrappers, with its own critical-section macros and panic print.
 */
#pragma once

#include <stdint.h>
#include <stdbool.h>
#include <stdio.h>

#include "FreeRTOS.h"
#include "task.h"

#include "duneos/hal_time.h"

#define OSAL_BACKEND_FREERTOS_POSIX 1

/* The standard API has one critical section for the core, no lock; the ISR form
 * hands back the interrupt state, which the lock carries. */
typedef struct { UBaseType_t _saved; } osal_spinlock_t;
#define OSAL_SPINLOCK_INIT { 0 }

typedef StaticTask_t osal_static_tcb_t;
#define OSAL_NUM_CORES 1

typedef StaticSemaphore_t osal_static_sem_t;
typedef struct {
    StaticTimer_t timer;
    void        (*cb)(void *arg);
    void         *arg;
} osal_static_timer_t;

static inline void osal_task_yield(void) { taskYIELD(); }

static inline osal_task_t osal_task_current(void) { return (osal_task_t)xTaskGetCurrentTaskHandle(); }

static inline const char *osal_task_name(osal_task_t handle)
{
    return pcTaskGetName((TaskHandle_t)handle);
}

static inline uint32_t osal_task_stack_high_water(osal_task_t handle)
{
    return (uint32_t)uxTaskGetStackHighWaterMark((TaskHandle_t)handle) *
           (uint32_t)sizeof(StackType_t);
}

static inline int osal_core_id(void) { return 0; }

static inline void osal_yield_from_isr(bool woken) { portYIELD_FROM_ISR(woken ? pdTRUE : pdFALSE); }

static inline void osal_delay_ms(uint32_t ms) { vTaskDelay(pdMS_TO_TICKS(ms)); }

static inline uint32_t osal_uptime_ms(void)
{
    return (uint32_t)(duneos_hal_monotonic_us() / 1000);
}

static inline void osal_critical_enter(osal_spinlock_t *lock) { (void)lock; taskENTER_CRITICAL(); }
static inline void osal_critical_exit(osal_spinlock_t *lock)  { (void)lock; taskEXIT_CRITICAL(); }

static inline void osal_critical_enter_isr(osal_spinlock_t *lock)
{
    lock->_saved = taskENTER_CRITICAL_FROM_ISR();
}

static inline void osal_critical_exit_isr(osal_spinlock_t *lock)
{
    taskEXIT_CRITICAL_FROM_ISR(lock->_saved);
}

/* No interrupt context on this port: the task form is the one that runs. */
static inline void osal_critical_enter_safe(osal_spinlock_t *lock) { osal_critical_enter(lock); }
static inline void osal_critical_exit_safe(osal_spinlock_t *lock)  { osal_critical_exit(lock); }

#define osal_panic_print(...) fprintf(stderr, __VA_ARGS__)
