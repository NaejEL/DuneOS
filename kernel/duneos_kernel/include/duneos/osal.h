/*
 * duneos/osal.h — the kernel's single seam over the RTOS (Phase 26, ADR 050).
 *
 * OSAL abstracts task lifecycle, delays/time, mutexes, binary & counting
 * semaphores, queues/mailboxes, timers, the allocator's capability classes,
 * recursive mutexes, event groups, a per-task semaphore, a microsecond
 * one-shot timer (ADR 078, class C: what a vendor blob's OS adapter needs),
 * critical sections and the last-resort panic print — and deliberately NOT the scheduler choice (FreeRTOS stays), NOT the
 * arch HAL (OSAL time is built on duneos_hal_monotonic_us, per ADR 009), and
 * NOT app-facing threading (apps keep POSIX pthreads via duneos_api_t).
 *
 * Backends share this header:
 *   - osal_freertos.c (the standard FreeRTOS API) with osal_freertos_esp.c (the
 *     Espressif part) on target, one OSAL call ↔ one FreeRTOS/esp call;
 *   - osal_pthread.c   on host, so OSAL-dependent core logic is testable
 *                      under gcc without ESP-IDF (the tests/host/ pattern);
 *   - osal_freertos.c over upstream FreeRTOS-Kernel's GCC/Posix port, in the
 *     host conformance run.
 *
 * The header is hermetic: it names no RTOS or SDK header and tests no platform
 * macro. What a backend decides — the critical-section type, the static TCB, the
 * core count and the hot-path inline wrappers — comes from "duneos/osal_backend.h",
 * which the build resolves: the ESP-IDF kernel component puts
 * include/duneos/backend/esp_idf/ ahead of include/, everything else gets
 * include/duneos/osal_backend.h (plain prototypes, an opaque spinlock).
 *
 * Error convention (ADR 001): int-returning calls yield 0 on success and
 * -errno on failure.
 *
 * Contract: ADR 050, "OSAL-05: the backend contract". Clauses C1..C19 say what
 * every backend promises; the comments below cite them as [Cn], and
 * tests/host/osal_conformance_suite.c holds the tests.
 */
#pragma once

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

#include "duneos/hal_time.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Timeout sentinel for the *_take / *_send / *_receive calls: block forever [C15]. */
#define OSAL_WAIT_FOREVER UINT32_MAX

/* No core affinity — let the scheduler place the task on any core. Core 0 and
 * OSAL_CORE_ANY are always valid; a core_id >= OSAL_NUM_CORES means ANY [C17]. */
#define OSAL_CORE_ANY (-1)

/* Opaque handles. FreeRTOS task/semaphore/queue handles are all pointers, so a
 * void* typedef is both the on-target representation and a valid host stand-in. */
typedef void *osal_task_t;
typedef void *osal_mutex_t;
typedef void *osal_sem_t;
typedef void *osal_queue_t;
typedef void *osal_timer_t;
typedef void *osal_rmutex_t;
typedef void *osal_evgrp_t;
typedef void *osal_utimer_t;

typedef void (*osal_task_func_t)(void *arg);

typedef struct {
    const char       *name;
    osal_task_func_t  func;
    void             *arg;
    uint32_t          stack_size;       /* bytes [C13] */
    uint8_t           priority;         /* 0 (idle) … osal_max_priority(), higher wins [C5] */
    bool              use_psram_stack;  /* place the stack in PSRAM (dynamic alloc) */
    int               core_id;          /* OSAL_CORE_ANY or a physical core index [C17] */

    /* For osal_task_create_static only. When static_stack is NULL the backend
     * allocates the TCB and a 16-byte-aligned stack itself (owning the Xtensa
     * alignment + StaticTask_t lifetime contract, CLAUDE.md). When non-NULL,
     * both buffers are caller-owned and must outlive the task. */
    void             *static_tcb;       /* StaticTask_t storage */
    void             *static_stack;     /* stack buffer, 16-byte aligned */
} osal_task_config_t;

/* --- Critical sections -----------------------------------------------------
 * osal_spinlock_t, OSAL_SPINLOCK_INIT (the unlocked initializer, which is not
 * necessarily all-zero), osal_static_tcb_t (caller-owned TCB storage for
 * osal_task_create_static) and OSAL_NUM_CORES come from the backend. */
#include "duneos/osal_backend.h"

/* --- Tasks -----------------------------------------------------------------
 * Equal priorities are time-sliced [C6]. A task function never returns: it ends with osal_task_delete(NULL) [C1, C3].
 * Delete of another task is complete when it returns [C2]; suspend does not
 * nest and osal_task_suspend(NULL) blocks until resumed [C4]. osal_task_suspend of
 * another task returns once that task runs on no core: from then on it can be
 * checked, resumed or deleted without a race against a core still running it [C20].
 * None of the three is called inside a critical section [C9]. */
int  osal_task_create_static(const osal_task_config_t *cfg, osal_task_t *out_handle);
int  osal_task_create(const osal_task_config_t *cfg, osal_task_t *out_handle);
void osal_task_delete(osal_task_t handle);
void osal_task_suspend(osal_task_t handle);
void osal_task_resume(osal_task_t handle);

/* Stack-canary overflow hook [C14]. The backend owns the RTOS callback; it passes the
 * offending task and name to this handler (ISR context) and, when it returns
 * false or none is set, aborts. true = the kernel dealt with it. */
typedef bool (*osal_stack_overflow_fn)(osal_task_t task, const char *name);
void osal_set_stack_overflow_handler(osal_stack_overflow_fn fn);

/* --- Timers ----------------------------------------------------------------
 * The callback runs in the RTOS timer-service context (a task, not an ISR),
 * with the arg given at creation, and must not block; it never fires before
 * its period minus one tick. A timer is created stopped [C8]. */
typedef void (*osal_timer_cb_t)(void *arg);

osal_timer_t osal_timer_create(const char *name, uint32_t period_ms, bool auto_reload,
                               osal_timer_cb_t cb, void *arg);
int  osal_timer_start(osal_timer_t timer);
/* The same, in caller-owned storage (osal_static_timer_t), never freed; the callback is
 * called with NULL, so the storage is the RTOS's own timer and nothing more. And a start
 * from an interrupt, in the ISR-safe subset [C7, C8]. *higher_prio_task_woken is written
 * when the pointer is non-NULL. 0, or -ENOSPC when the timer service has no room. */
osal_timer_t osal_timer_create_static(const char *name, uint32_t period_ms, bool auto_reload,
                                      osal_timer_cb_t cb, osal_static_timer_t *storage);
int  osal_timer_start_from_isr(osal_timer_t timer, bool *higher_prio_task_woken);

/* --- Memory ----------------------------------------------------------------
 * Exactly one capability class per call (ADR 003, addendum OSAL-02). The
 * values are distinct single bits (0 = internal), so ORing two classes gives a
 * value osal_mem_class_valid() rejects: the alloc calls return NULL for it and
 * osal_mem_info reports zeros, instead of silently serving another memory type.
 * OSAL_MEM_INTERNAL is the default; OSAL_MEM_EXTERNAL is PSRAM and falls back
 * to internal RAM when the target has none. OSAL_MEM_EXEC is
 * instruction-fetchable RAM (word access only), OSAL_MEM_DMA is DMA-capable (no
 * fallback), OSAL_MEM_ANY is whatever the general heap serves for a plain
 * malloc(), OSAL_MEM_BYTE is any byte-addressable RAM: the last four exist for
 * the kernel's own pools and accounting. Memory from any alloc call is
 * released by osal_mem_free. */
#define OSAL_MEM_INTERNAL 0x00u
#define OSAL_MEM_EXTERNAL 0x01u
#define OSAL_MEM_EXEC     0x02u
#define OSAL_MEM_DMA      0x04u
#define OSAL_MEM_ANY      0x08u
#define OSAL_MEM_BYTE     0x10u

static inline bool osal_mem_class_valid(uint32_t flags)
{
    return flags <= OSAL_MEM_BYTE && (flags & (flags - 1u)) == 0u;
}

typedef struct {
    size_t total_free;
    size_t total_allocated;
    size_t largest_free;
    size_t min_free;       /* low-water mark of total_free since boot */
} osal_mem_info_t;

void *osal_mem_alloc(size_t size, uint32_t flags);
void *osal_mem_calloc(size_t n, size_t size, uint32_t flags);
void *osal_mem_realloc(void *ptr, size_t size, uint32_t flags);
void *osal_mem_aligned_alloc(size_t align, size_t size, uint32_t flags);
void  osal_mem_free(void *ptr);
void  osal_mem_info(uint32_t flags, osal_mem_info_t *out);

/* --- Mutexes: not recursive, unlock by a non-holder is -EPERM [C10] ---------- */
osal_mutex_t osal_mutex_create(void);
int  osal_mutex_lock(osal_mutex_t mutex);
int  osal_mutex_trylock(osal_mutex_t mutex);
int  osal_mutex_unlock(osal_mutex_t mutex);
/* Like osal_mutex_lock, waiting at most timeout_ms (0 never blocks, OSAL_WAIT_FOREVER
 * waits for ever): 0, or -ETIMEDOUT when it was not obtained [C10]. */
int  osal_mutex_lock_timeout(osal_mutex_t mutex, uint32_t timeout_ms);
void osal_mutex_destroy(osal_mutex_t mutex);

/* --- Binary + counting semaphores: binary starts empty, give past the maximum
 *     is -EOVERFLOW [C11]. A give publishes the caller's earlier writes [C21]. The _from_isr form is in the ISR-safe subset [C7]. */
osal_sem_t osal_sem_create_binary(void);
osal_sem_t osal_sem_create_counting(uint32_t max_count, uint32_t initial_count);
int  osal_sem_take(osal_sem_t sem, uint32_t timeout_ms);
int  osal_sem_give(osal_sem_t sem);
int  osal_sem_give_from_isr(osal_sem_t sem, bool *higher_prio_task_woken);
void osal_sem_destroy(osal_sem_t sem);
/* A binary semaphore in caller-owned storage (osal_static_sem_t, from the backend), for
 * what must exist at a fixed address and cost no heap: same rules as
 * osal_sem_create_binary [C11]. NULL when storage is NULL. It is never destroyed. The handle is
 * the storage's address, and the handle osal_task_sem gives may be used as such storage too: lwIP
 * passes the address of a semaphore, wherever it lives. */
osal_sem_t osal_sem_create_binary_static(osal_static_sem_t *storage);

/* --- Queues / mailboxes (IPC): FIFO, copying, -ETIMEDOUT when full or empty [C12];
 *     _from_isr is in the ISR-safe subset [C7] ------------------------------- */
/* An item is at most 160 bytes (the scheduler core copies it with the lock held): a larger item_size gives NULL.
 * The kernel's largest item is 132 bytes. */
osal_queue_t osal_queue_create(uint32_t length, uint32_t item_size);
int  osal_queue_send(osal_queue_t queue, const void *item, uint32_t timeout_ms);
int  osal_queue_send_front(osal_queue_t queue, const void *item, uint32_t timeout_ms);
int  osal_queue_send_from_isr(osal_queue_t queue, const void *item,
                              bool *higher_prio_task_woken);
int  osal_queue_receive(osal_queue_t queue, void *out_item, uint32_t timeout_ms);
uint32_t osal_queue_count(osal_queue_t queue);   /* items waiting now; from a task */
void osal_queue_destroy(osal_queue_t queue);

/* --- Recursive mutexes -----------------------------------------------------
 * The owner may take it again; each lock needs its own unlock [C10]. */
osal_rmutex_t osal_rmutex_create(void);
int  osal_rmutex_lock(osal_rmutex_t mutex, uint32_t timeout_ms);
int  osal_rmutex_unlock(osal_rmutex_t mutex);
void osal_rmutex_destroy(osal_rmutex_t mutex);

/* --- Event groups ----------------------------------------------------------
 * Only the low 24 bits exist (the RTOS keeps the rest for itself): a call that
 * names a higher bit returns -EINVAL. osal_evgrp_wait returns 0 when the
 * condition held and -ETIMEDOUT when it did not; *out_bits (optional) is the
 * group's value when the wait ended, before a clear_on_exit clears it [C12]. */
#define OSAL_EVGRP_BITS 0x00FFFFFFu

osal_evgrp_t osal_evgrp_create(void);
void osal_evgrp_destroy(osal_evgrp_t group);
int  osal_evgrp_set(osal_evgrp_t group, uint32_t bits);
int  osal_evgrp_set_from_isr(osal_evgrp_t group, uint32_t bits,
                             bool *higher_prio_task_woken);
int  osal_evgrp_clear(osal_evgrp_t group, uint32_t bits);
int  osal_evgrp_get(osal_evgrp_t group, uint32_t *out_bits);
int  osal_evgrp_wait(osal_evgrp_t group, uint32_t bits, bool clear_on_exit,
                     bool wait_all, uint32_t timeout_ms, uint32_t *out_bits);

/* --- Microsecond timer -----------------------------------------------------
 * Unlike osal_timer_*, the delay is in microseconds and is given at each start.
 * The callback runs in the timer-service context, not an ISR. Starting a timer
 * that is running re-arms it. osal_utimer_stop on an idle timer returns 0 [C8]. */
osal_utimer_t osal_utimer_create(const char *name, osal_timer_cb_t cb, void *arg);
int  osal_utimer_start_once(osal_utimer_t timer, uint64_t delay_us);
/* The same, again every period_us (1..UINT32_MAX) until stopped or started anew. */
int  osal_utimer_start_periodic(osal_utimer_t timer, uint32_t period_us);
int  osal_utimer_stop(osal_utimer_t timer);
void osal_utimer_destroy(osal_utimer_t timer);

/* --- Per-task semaphore, scheduler facts ------------------------------------
 * osal_task_sem returns the calling task's own binary semaphore, made on first
 * use and released when the task ends (NULL when out of memory) [C16]. */
osal_sem_t osal_task_sem(void);
bool       osal_in_isr(void);                  /* [C7] */
uint32_t   osal_ms_to_ticks(uint32_t ms);      /* OSAL_WAIT_FOREVER stays itself [C15] */
uint32_t   osal_ticks_to_ms(uint32_t ticks);
uint32_t   osal_max_priority(void);            /* the highest valid task priority, >= 7 [C5] */
uint32_t   osal_core_count(void);              /* 1 on a single-core chip */

/* The next pthread_create of the calling task starts at `prio` (0: the backend's default) and
 * pinned to `core` (-1: no affinity); osal_thread_place_clear puts the backend's default back.
 * ESP-IDF has no way to delete a pthread config: the first call allocates one small block that
 * the calling task keeps until it exits, and clear overwrites it with the default. The host's
 * pthread backend has no such control: it accepts both and does nothing. 0 or -errno. */
int        osal_thread_place_next(int prio, int core);
void       osal_thread_place_clear(void);
/* Runs hook from the idle task of core 0 on each pass; the hook must be ISR-safe,
 * take no lock and allocate nothing [C19]. The backend keeps the idle loop's
 * wait-for-interrupt running. 0 or -errno (-ENOTSUP where there is no idle task). */
int        osal_idle_hook_register(void (*hook)(void));

/* --- Delays / time, critical sections, panic print -------------------------
 * Hot-/boot-path wrappers are static inline on target so they add no call
 * frame (LEG-37); off-target they are plain prototypes the host backend
 * defines. Delays last at least ms minus one tick, osal_uptime_ms is the HAL
 * clock [C15], which keeps running while a tickless backend sleeps and whose
 * timers are late, never early [C18]; a critical section nests per lock, excludes other cores on the
 * same lock and holds nothing that blocks [C9]; the _isr pair and
 * osal_yield_from_isr are in the ISR-safe subset [C7]. osal_panic_print is last-resort output that bypasses the VFS and
 * the allocator — it must NEVER be rerouted to klog_e/dprintf (CLAUDE.md).
 *
 * The backend declares or defines, under these names: osal_task_yield,
 * osal_task_current, osal_task_name (NULL = the calling task),
 * osal_task_stack_high_water (bytes [C13]), osal_core_id, osal_yield_from_isr,
 * osal_delay_ms, osal_uptime_ms, osal_critical_enter/_exit, osal_critical_enter_isr/
 * _exit_isr, osal_critical_enter_safe/_exit_safe (a section entered from a task or from
 * an interrupt of the same core, whichever the caller is in: the _isr pair is for code
 * that is always in one, [C9]) and osal_panic_print. */

#ifdef __cplusplus
}
#endif
