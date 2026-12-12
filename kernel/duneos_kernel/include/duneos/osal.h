/*
 * duneos/osal.h — the kernel's single seam over the RTOS (Phase 26, ADR 050).
 *
 * OSAL abstracts task lifecycle, delays/time, mutexes, binary & counting
 * semaphores, queues/mailboxes, critical sections and the last-resort panic
 * print — and deliberately NOT the scheduler choice (FreeRTOS stays), NOT the
 * arch HAL (OSAL time is built on duneos_hal_monotonic_us, per ADR 009), and
 * NOT app-facing threading (apps keep POSIX pthreads via duneos_api_t).
 *
 * Two backends share this header:
 *   - osal_freertos.c  on-target, one OSAL call ↔ one FreeRTOS/esp call;
 *   - osal_pthread.c   on host, so OSAL-dependent core logic is testable
 *                      under gcc without ESP-IDF (the tests/host/ pattern).
 *
 * The header parses standalone (gcc -fsyntax-only -I include): the on-target
 * FreeRTOS types and the hot-path inline wrappers are only pulled in when
 * ESP_PLATFORM is defined; otherwise plain prototypes and an opaque spinlock
 * stand in, which the host backend defines.
 *
 * Error convention (ADR 001): int-returning calls yield 0 on success and
 * -errno on failure.
 */
#pragma once

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

#include "duneos/hal_time.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Timeout sentinel for the *_take / *_send / *_receive calls: block forever. */
#define OSAL_WAIT_FOREVER UINT32_MAX

/* No core affinity — let the scheduler place the task on any core. */
#define OSAL_CORE_ANY (-1)

/* Opaque handles. FreeRTOS task/semaphore/queue handles are all pointers, so a
 * void* typedef is both the on-target representation and a valid host stand-in. */
typedef void *osal_task_t;
typedef void *osal_mutex_t;
typedef void *osal_sem_t;
typedef void *osal_queue_t;

typedef void (*osal_task_func_t)(void *arg);

typedef struct {
    const char       *name;
    osal_task_func_t  func;
    void             *arg;
    uint32_t          stack_size;       /* bytes */
    uint8_t           priority;         /* 0 (idle) … configMAX_PRIORITIES-1 */
    bool              use_psram_stack;  /* place the stack in PSRAM (dynamic alloc) */
    int               core_id;          /* OSAL_CORE_ANY or a physical core index */

    /* For osal_task_create_static only. When static_stack is NULL the backend
     * allocates the TCB and a 16-byte-aligned stack itself (owning the Xtensa
     * alignment + StaticTask_t lifetime contract, CLAUDE.md). When non-NULL,
     * both buffers are caller-owned and must outlive the task. */
    void             *static_tcb;       /* StaticTask_t storage */
    void             *static_stack;     /* stack buffer, 16-byte aligned */
} osal_task_config_t;

/* --- Critical sections -----------------------------------------------------
 * osal_spinlock_t is the real portMUX_TYPE on target so the inline enter/exit
 * are a literal portENTER/EXIT_CRITICAL; a layout-neutral stand-in keeps the
 * header parseable off-target. OSAL_SPINLOCK_INIT mirrors the on-target
 * unlocked initializer exactly (which is NOT all-zero on ESP targets). */
#ifdef ESP_PLATFORM
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_rom_sys.h"

typedef portMUX_TYPE osal_spinlock_t;
#define OSAL_SPINLOCK_INIT portMUX_INITIALIZER_UNLOCKED
#else
typedef struct { uint32_t _owner; uint32_t _count; } osal_spinlock_t;
#define OSAL_SPINLOCK_INIT { 0u, 0u }
#endif

/* --- Tasks ----------------------------------------------------------------- */
int  osal_task_create_static(const osal_task_config_t *cfg, osal_task_t *out_handle);
int  osal_task_create(const osal_task_config_t *cfg, osal_task_t *out_handle);
void osal_task_delete(osal_task_t handle);
void osal_task_suspend(osal_task_t handle);
void osal_task_resume(osal_task_t handle);

/* --- Mutexes --------------------------------------------------------------- */
osal_mutex_t osal_mutex_create(void);
int  osal_mutex_lock(osal_mutex_t mutex);
int  osal_mutex_trylock(osal_mutex_t mutex);
int  osal_mutex_unlock(osal_mutex_t mutex);
void osal_mutex_destroy(osal_mutex_t mutex);

/* --- Binary + counting semaphores ------------------------------------------ */
osal_sem_t osal_sem_create_binary(void);
osal_sem_t osal_sem_create_counting(uint32_t max_count, uint32_t initial_count);
int  osal_sem_take(osal_sem_t sem, uint32_t timeout_ms);
int  osal_sem_give(osal_sem_t sem);
int  osal_sem_give_from_isr(osal_sem_t sem, bool *higher_prio_task_woken);
void osal_sem_destroy(osal_sem_t sem);

/* --- Queues / mailboxes (IPC) ---------------------------------------------- */
osal_queue_t osal_queue_create(uint32_t length, uint32_t item_size);
int  osal_queue_send(osal_queue_t queue, const void *item, uint32_t timeout_ms);
int  osal_queue_send_from_isr(osal_queue_t queue, const void *item,
                              bool *higher_prio_task_woken);
int  osal_queue_receive(osal_queue_t queue, void *out_item, uint32_t timeout_ms);
void osal_queue_destroy(osal_queue_t queue);

/* --- Delays / time, critical sections, panic print -------------------------
 * Hot-/boot-path wrappers are static inline on target so they add no call
 * frame (LEG-37). Off-target they are plain prototypes the host backend
 * defines. osal_panic_print is last-resort output that bypasses the VFS and
 * the allocator — it must NEVER be rerouted to klog_e/dprintf (CLAUDE.md). */
#ifdef ESP_PLATFORM

static inline void osal_task_yield(void) { taskYIELD(); }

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
static inline void osal_critical_exit_isr(osal_spinlock_t *lock)  { portEXIT_CRITICAL_ISR(lock); }

#define osal_panic_print(...) esp_rom_printf(__VA_ARGS__)

#else /* host / standalone parse */

void     osal_task_yield(void);
void     osal_delay_ms(uint32_t ms);
uint32_t osal_uptime_ms(void);
void     osal_critical_enter(osal_spinlock_t *lock);
void     osal_critical_exit(osal_spinlock_t *lock);
void     osal_critical_enter_isr(osal_spinlock_t *lock);
void     osal_critical_exit_isr(osal_spinlock_t *lock);
void     osal_panic_print(const char *fmt, ...);

#endif /* ESP_PLATFORM */

#ifdef __cplusplus
}
#endif
