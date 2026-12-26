/*
 * duneos/osal_backend.h — the ESP-IDF FreeRTOS flavour of what duneos/osal.h
 * leaves to the backend: the critical-section type, the static TCB, the core
 * count and the hot-/boot-path wrappers.
 *
 * kernel/duneos_kernel/CMakeLists.txt puts this directory ahead of include/ on the
 * kernel component's include path, so `#include "duneos/osal_backend.h"` in osal.h
 * lands here on target and on include/duneos/osal_backend.h (the host one) elsewhere.
 *
 * The wrappers are static inline on purpose: they add no call frame on the boot path
 * (LEG-37), and cross `nm` of the kernel ELF lists none of them out of line. The
 * Espressif-only names (portMUX_TYPE, portENTER_CRITICAL(, xPortGetCoreID) live here
 * and in osal_freertos_esp.c, nowhere in the standard-API part.
 */
#pragma once

#include <stdint.h>
#include <stdbool.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_rom_sys.h"

#include "duneos/hal_time.h"

#define OSAL_BACKEND_FREERTOS_ESP_IDF 1

/* The real portMUX_TYPE, so the inline enter/exit are a literal portENTER/EXIT_CRITICAL.
 * OSAL_SPINLOCK_INIT is the unlocked initializer, which is NOT all-zero on ESP targets. */
typedef portMUX_TYPE osal_spinlock_t;
#define OSAL_SPINLOCK_INIT portMUX_INITIALIZER_UNLOCKED

/* Caller-owned TCB storage for osal_task_create_static (the StaticTask_t). */
typedef StaticTask_t osal_static_tcb_t;

/* Caller-owned storage of osal_sem_create_binary_static and osal_timer_create_static: the
 * RTOS's own static types, so a static object costs what it cost before the OSAL. */
typedef StaticSemaphore_t osal_static_sem_t;
typedef struct {
    StaticTimer_t timer;
} osal_static_timer_t;
#define OSAL_NUM_CORES portNUM_PROCESSORS

static inline void osal_task_yield(void) { taskYIELD(); }

static inline osal_task_t osal_task_current(void) { return (osal_task_t)xTaskGetCurrentTaskHandle(); }

/* NULL = the calling task. */
static inline const char *osal_task_name(osal_task_t handle)
{
    return pcTaskGetName((TaskHandle_t)handle);
}

/* Lowest free stack ever seen, in BYTES (FreeRTOS counts StackType_t units) [C13]. */
static inline uint32_t osal_task_stack_high_water(osal_task_t handle)
{
    return (uint32_t)uxTaskGetStackHighWaterMark((TaskHandle_t)handle) *
           (uint32_t)sizeof(StackType_t);
}

/* Lowest address of the task's stack (NULL = the calling task), and which way the
 * stack grows: a caller that measures the room left below its stack pointer
 * needs both, and must still read the start on every board (a guard behind a
 * config macro once compiled to nothing). */
static inline uintptr_t osal_task_stack_start(osal_task_t handle)
{
    return (uintptr_t)xTaskGetStackStart((TaskHandle_t)handle);
}
#define OSAL_STACK_GROWTH portSTACK_GROWTH

static inline int osal_core_id(void) { return (int)xPortGetCoreID(); }

/* An interrupt taken while the flash cache is off calls these: a copy left out of line would be in flash. */
#define OSAL_ISR_INLINE static inline __attribute__((always_inline))

OSAL_ISR_INLINE void osal_yield_from_isr(bool woken) { portYIELD_FROM_ISR(woken); }

static inline void osal_delay_ms(uint32_t ms) { vTaskDelay(pdMS_TO_TICKS(ms)); }

static inline uint32_t osal_uptime_ms(void)
{
    return (uint32_t)(duneos_hal_monotonic_us() / 1000);
}

static inline void osal_critical_enter(osal_spinlock_t *lock) { portENTER_CRITICAL(lock); }
static inline void osal_critical_exit(osal_spinlock_t *lock)  { portEXIT_CRITICAL(lock); }

/* ISR-context critical section: a driver ISR signalling select() holds the same
 * spinlock as the task path, but must enter it through the _ISR port macro so
 * the interrupt state is saved/restored correctly (vfs_dev's select notify). */
static inline void osal_critical_enter_isr(osal_spinlock_t *lock) { portENTER_CRITICAL_ISR(lock); }
OSAL_ISR_INLINE void osal_critical_enter_safe(osal_spinlock_t *lock) { portENTER_CRITICAL_SAFE(lock); }
OSAL_ISR_INLINE void osal_critical_exit_safe(osal_spinlock_t *lock)  { portEXIT_CRITICAL_SAFE(lock); }
static inline void osal_critical_exit_isr(osal_spinlock_t *lock)  { portEXIT_CRITICAL_ISR(lock); }

#define osal_panic_print(...) esp_rom_printf(__VA_ARGS__)
