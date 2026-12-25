/*
 * duneos/osal_backend.h — what duneos/osal.h leaves to the backend, for the one
 * that needs no RTOS header: the host pthread backend (osal_pthread.c) and a
 * standalone parse of osal.h. A build that links an RTOS backend puts that
 * backend's directory ahead of this one on the include path and its own
 * duneos/osal_backend.h wins (the ESP-IDF one is include/duneos/backend/esp_idf/).
 *
 * The wrappers are plain prototypes here, defined by the backend.
 */
#pragma once

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

typedef struct { uint32_t _owner; uint32_t _count; } osal_spinlock_t;
#define OSAL_SPINLOCK_INIT { 0u, 0u }

typedef struct { _Alignas(max_align_t) uint8_t _opaque[512]; } osal_static_tcb_t;
#ifndef OSAL_NUM_CORES
#define OSAL_NUM_CORES 1
#endif
typedef struct { _Alignas(max_align_t) uint8_t _opaque[160]; } osal_static_sem_t;
typedef struct { _Alignas(max_align_t) uint8_t _opaque[224]; } osal_static_timer_t;

void        osal_task_yield(void);
osal_task_t osal_task_current(void);
const char *osal_task_name(osal_task_t handle);
uint32_t    osal_task_stack_high_water(osal_task_t handle);
uintptr_t   osal_task_stack_start(osal_task_t handle);
#define OSAL_STACK_GROWTH (-1)
int         osal_core_id(void);
void        osal_yield_from_isr(bool woken);
void        osal_delay_ms(uint32_t ms);
uint32_t    osal_uptime_ms(void);
void        osal_critical_enter(osal_spinlock_t *lock);
void        osal_critical_exit(osal_spinlock_t *lock);
void        osal_critical_enter_isr(osal_spinlock_t *lock);
void        osal_critical_exit_isr(osal_spinlock_t *lock);
void        osal_critical_enter_safe(osal_spinlock_t *lock);
void        osal_critical_exit_safe(osal_spinlock_t *lock);
void        osal_panic_print(const char *fmt, ...);
