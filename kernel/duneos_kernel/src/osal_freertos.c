/*
 * osal_freertos.c — the FreeRTOS OSAL backend, standard-API part (Phase 26, ADR 050).
 *
 * Each function is a thin, mechanical pass-through to the FreeRTOS call named in the
 * SPEC-osal primitive↔FreeRTOS map. No policy lives here: scheduler choice, priorities
 * and affinity are the caller's, the arch HAL owns time. Return values follow ADR 001
 * (0 / -errno).
 *
 * This file calls only what upstream FreeRTOS-Kernel has. Everything a port decides
 * comes from its two headers (duneos/osal_backend.h and duneos/osal_freertos_port.h,
 * which also pull in the RTOS headers) and from the functions it defines itself:
 * the allocator (osal_mem_*), core pinning when the port has several cores, and
 * whichever of the microsecond timer, the idle hook and the per-task semaphore it
 * claims with OSAL_PORT_HAS_USEC_TIMER / _IDLE_HOOK / _TASK_SEM. Without a claim this
 * file provides a generic one on the RTOS timer, the idle hook and the task-local
 * storage. The ESP-IDF port is osal_freertos_esp.c; the host conformance run uses
 * the GCC/Posix port (tests/host/freertos_posix/).
 *
 * The hot-/boot-path wrappers (delay, uptime, yield, critical sections, panic print)
 * are static inline in the backend header to avoid adding a stack frame on paths the
 * LEG-37 lesson flags; they are intentionally absent from this file.
 */
#include "duneos/osal.h"
#include "duneos/osal_freertos_port.h"

#include <errno.h>
#include <string.h>

/* Where the port puts the calls an interrupt makes while the flash cache is off. */
#ifndef OSAL_PORT_ISR_ATTR
#define OSAL_PORT_ISR_ATTR
#endif

#ifndef OSAL_PORT_TLS_INDEX
#define OSAL_PORT_TLS_INDEX 0
#endif

static inline TickType_t osal_ticks(uint32_t timeout_ms)
{
    return (timeout_ms == OSAL_WAIT_FOREVER) ? portMAX_DELAY
                                             : pdMS_TO_TICKS(timeout_ms);
}

/* --- Tasks ----------------------------------------------------------------- */

int osal_task_create_static(const osal_task_config_t *cfg, osal_task_t *out_handle)
{
    if (!cfg || !cfg->func) {
        return -EINVAL;
    }

    StaticTask_t *tcb        = cfg->static_tcb;
    StackType_t  *stack      = cfg->static_stack;
    bool          owns_alloc = (stack == NULL);

    if (owns_alloc) {
        const uint32_t cls = cfg->use_psram_stack ? OSAL_MEM_EXTERNAL : OSAL_MEM_INTERNAL;
        tcb   = osal_mem_alloc(sizeof(StaticTask_t), cls);
        /* Xtensa CALL0/CALL8 ABI requires a 16-byte-aligned stack base. */
        stack = osal_mem_aligned_alloc(16, cfg->stack_size, cls);
        if (!tcb || !stack) {
            osal_mem_free(tcb);
            osal_mem_free(stack);
            return -ENOMEM;
        }
    }

    const uint32_t depth = OSAL_PORT_STACK_DEPTH(cfg->stack_size);

    TaskHandle_t handle;
#if OSAL_PORT_MULTICORE
    if (cfg->core_id >= 0 && cfg->core_id < OSAL_NUM_CORES) {
        handle = osal_port_task_create_static_pinned(cfg, stack, tcb);
    } else
#endif
    {
        handle = xTaskCreateStatic(cfg->func, cfg->name, depth, cfg->arg,
                                   cfg->priority, stack, tcb);
    }

    if (!handle) {
        if (owns_alloc) {
            osal_mem_free(tcb);
            osal_mem_free(stack);
        }
        return -ENOMEM;
    }

    if (out_handle) {
        *out_handle = handle;
    }
    return 0;
}

int osal_task_create(const osal_task_config_t *cfg, osal_task_t *out_handle)
{
    if (!cfg || !cfg->func) {
        return -EINVAL;
    }

    TaskHandle_t handle = NULL;
    const uint32_t depth = OSAL_PORT_STACK_DEPTH(cfg->stack_size);

#if OSAL_PORT_MULTICORE
    if (cfg->core_id >= 0 && cfg->core_id < OSAL_NUM_CORES) {
        handle = osal_port_task_create_pinned(cfg);
    } else
#endif
    {
        if (xTaskCreate(cfg->func, cfg->name, depth, cfg->arg,
                        cfg->priority, &handle) != pdPASS) {
            handle = NULL;
        }
    }

    if (!handle) {
        return -ENOMEM;
    }

    if (out_handle) {
        *out_handle = handle;
    }
    return 0;
}

#ifndef OSAL_PORT_HAS_TASK_SEM

static volatile unsigned s_task_sem_released;

/* The conformance runner's probe: how many task semaphores a dying task released. */
unsigned osal_freertos_task_sem_released(void)
{
    return s_task_sem_released;
}

static osal_sem_t task_sem_of(TaskHandle_t task)
{
    return pvTaskGetThreadLocalStoragePointer(task, OSAL_PORT_TLS_INDEX);
}

static void task_sem_release(osal_sem_t sem)
{
    if (sem) {
        osal_sem_destroy(sem);
        s_task_sem_released++;
    }
}

#endif /* OSAL_PORT_HAS_TASK_SEM */

void osal_task_delete(osal_task_t handle)
{
#if OSAL_PORT_MULTICORE
    /* C2: vTaskDelete of a task another core is running only asks that core to switch away and
     * returns while the victim still executes. Stop it first, as C20 does, so the delete finds a
     * task that runs nowhere. A self-delete and a task already blocked or suspended need nothing
     * more than the suspend that is already cheap for them. */
    if (handle && (TaskHandle_t)handle != xTaskGetCurrentTaskHandle() && OSAL_PORT_DELETE_STOPS_FIRST()) {
        osal_task_suspend(handle);
    }
#endif
#ifndef OSAL_PORT_HAS_TASK_SEM
    /* Upstream FreeRTOS has no destructor for task-local storage, so the delete runs
     * the task semaphore's: in the ending task for a self-exit, in the deleter for
     * another task, once the victim is gone [C3, C16]. */
    TaskHandle_t task = (TaskHandle_t)handle;
    if (task == NULL || task == xTaskGetCurrentTaskHandle()) {
        task_sem_release(task_sem_of(NULL));
        vTaskDelete(NULL);
        return;
    }
    osal_sem_t sem = task_sem_of(task);
    vTaskDelete(task);
    task_sem_release(sem);
#else
    vTaskDelete((TaskHandle_t)handle);
#endif
}

void osal_task_suspend(osal_task_t handle)
{
    vTaskSuspend((TaskHandle_t)handle);
#if OSAL_PORT_MULTICORE
    /* C20: the RTOS only asks the other core to switch away; the call returns once
     * the task runs on no core and stays suspended. */
    if (handle && (TaskHandle_t)handle != xTaskGetCurrentTaskHandle()) {
        OSAL_PORT_TASK_SETTLE_SUSPENDED((TaskHandle_t)handle);
    }
#endif
}

void osal_task_resume(osal_task_t handle)
{
    vTaskResume((TaskHandle_t)handle);
}

/* --- Mutexes --------------------------------------------------------------- */

osal_mutex_t osal_mutex_create(void)
{
    return (osal_mutex_t)xSemaphoreCreateMutex();
}

int osal_mutex_lock(osal_mutex_t mutex)
{
    if (!mutex) {
        return -EINVAL;
    }
    return (xSemaphoreTake((SemaphoreHandle_t)mutex, portMAX_DELAY) == pdTRUE)
               ? 0 : -EBUSY;
}

int osal_mutex_lock_timeout(osal_mutex_t mutex, uint32_t timeout_ms)
{
    if (!mutex) {
        return -EINVAL;
    }
    return (xSemaphoreTake((SemaphoreHandle_t)mutex, osal_ticks(timeout_ms)) == pdTRUE)
               ? 0 : -ETIMEDOUT;
}

int osal_mutex_trylock(osal_mutex_t mutex)
{
    if (!mutex) {
        return -EINVAL;
    }
    return (xSemaphoreTake((SemaphoreHandle_t)mutex, 0) == pdTRUE) ? 0 : -EBUSY;
}

int osal_mutex_unlock(osal_mutex_t mutex)
{
    if (!mutex) {
        return -EINVAL;
    }
    /* Giving a mutex the caller does not hold trips an assert inside the RTOS, so the
     * -EPERM of C10 is decided before it. */
    if (xSemaphoreGetMutexHolder((SemaphoreHandle_t)mutex) != xTaskGetCurrentTaskHandle()) {
        return -EPERM;
    }
    return (xSemaphoreGive((SemaphoreHandle_t)mutex) == pdTRUE) ? 0 : -EPERM;
}

void osal_mutex_destroy(osal_mutex_t mutex)
{
    if (mutex) {
        vSemaphoreDelete((SemaphoreHandle_t)mutex);
    }
}

/* --- Binary + counting semaphores ------------------------------------------ */

osal_sem_t osal_sem_create_binary(void)
{
    return (osal_sem_t)xSemaphoreCreateBinary();
}

osal_sem_t osal_sem_create_binary_static(osal_static_sem_t *storage)
{
    if (!storage) {
        return NULL;
    }
    return (osal_sem_t)xSemaphoreCreateBinaryStatic(storage);
}

osal_sem_t osal_sem_create_counting(uint32_t max_count, uint32_t initial_count)
{
    return (osal_sem_t)xSemaphoreCreateCounting(max_count, initial_count);
}

int osal_sem_take(osal_sem_t sem, uint32_t timeout_ms)
{
    if (!sem) {
        return -EINVAL;
    }
    return (xSemaphoreTake((SemaphoreHandle_t)sem, osal_ticks(timeout_ms)) == pdTRUE)
               ? 0 : -ETIMEDOUT;
}

int osal_sem_give(osal_sem_t sem)
{
    if (!sem) {
        return -EINVAL;
    }
    return (xSemaphoreGive((SemaphoreHandle_t)sem) == pdTRUE) ? 0 : -EOVERFLOW;
}

int osal_sem_give_from_isr(osal_sem_t sem, bool *higher_prio_task_woken)
{
    if (!sem) {
        return -EINVAL;
    }
    BaseType_t woken = pdFALSE;
    BaseType_t ok    = xSemaphoreGiveFromISR((SemaphoreHandle_t)sem, &woken);
    if (higher_prio_task_woken) {
        *higher_prio_task_woken = (woken == pdTRUE);
    }
    return (ok == pdTRUE) ? 0 : -EOVERFLOW;
}

void osal_sem_destroy(osal_sem_t sem)
{
    if (sem) {
        vSemaphoreDelete((SemaphoreHandle_t)sem);
    }
}

/* --- Queues / mailboxes (IPC) ---------------------------------------------- */

osal_queue_t osal_queue_create(uint32_t length, uint32_t item_size)
{
    return (osal_queue_t)xQueueCreate(length, item_size);
}

int osal_queue_send(osal_queue_t queue, const void *item, uint32_t timeout_ms)
{
    if (!queue) {
        return -EINVAL;
    }
    return (xQueueSend((QueueHandle_t)queue, item, osal_ticks(timeout_ms)) == pdTRUE)
               ? 0 : -ETIMEDOUT;
}

int OSAL_PORT_ISR_ATTR osal_queue_send_from_isr(osal_queue_t queue, const void *item,
                                                bool *higher_prio_task_woken)
{
    if (!queue) {
        return -EINVAL;
    }
    BaseType_t woken = pdFALSE;
    BaseType_t ok    = xQueueSendFromISR((QueueHandle_t)queue, item, &woken);
    if (higher_prio_task_woken) {
        *higher_prio_task_woken = (woken == pdTRUE);
    }
    return (ok == pdTRUE) ? 0 : -ENOSPC;
}

int osal_queue_receive(osal_queue_t queue, void *out_item, uint32_t timeout_ms)
{
    if (!queue) {
        return -EINVAL;
    }
    return (xQueueReceive((QueueHandle_t)queue, out_item, osal_ticks(timeout_ms)) == pdTRUE)
               ? 0 : -ETIMEDOUT;
}

uint32_t osal_queue_count(osal_queue_t queue)
{
    return queue ? (uint32_t)uxQueueMessagesWaiting((QueueHandle_t)queue) : 0;
}

int osal_queue_send_front(osal_queue_t queue, const void *item, uint32_t timeout_ms)
{
    if (!queue || !item) {
        return -EINVAL;
    }
    return (xQueueSendToFront((QueueHandle_t)queue, item, osal_ticks(timeout_ms)) == pdTRUE)
               ? 0 : -ETIMEDOUT;
}

void osal_queue_destroy(osal_queue_t queue)
{
    if (queue) {
        vQueueDelete((QueueHandle_t)queue);
    }
}

/* --- Stack overflow hook --------------------------------------------------- */

static osal_stack_overflow_fn s_overflow_handler;

void osal_set_stack_overflow_handler(osal_stack_overflow_fn fn)
{
    s_overflow_handler = fn;
}

static inline __attribute__((always_inline))
bool overflow_dispatch(osal_task_t task, const char *name)
{
    osal_stack_overflow_fn fn = s_overflow_handler;
    return fn ? fn(task, name) : false;
}

/* The conformance runner's stand-in for a detection. */
bool osal_freertos_stack_overflow_dispatch(osal_task_t task, const char *name)
{
    return overflow_dispatch(task, name);
}

/* Called by FreeRTOS from the tick ISR (CONFIG_FREERTOS_CHECK_STACKOVERFLOW_CANARY);
 * the dispatch is forced inline: the hook gains no call frame. */
void vApplicationStackOverflowHook(TaskHandle_t task, char *name)
{
    if (overflow_dispatch((osal_task_t)task, name)) {
        return;
    }
    OSAL_PORT_ABORT("kernel task stack overflow");
}

/* --- Timers ---------------------------------------------------------------- */

/* The handle is the RTOS's: the timer's ID points at the callback and its argument, which
 * a dynamic timer allocates and a static one keeps in its caller's storage. */
typedef struct {
    osal_timer_cb_t cb;
    void           *arg;
} osal_timer_impl_t;

static void timer_trampoline(TimerHandle_t t)
{
    const osal_timer_impl_t *impl = pvTimerGetTimerID(t);
    impl->cb(impl->arg);
}

osal_timer_t osal_timer_create(const char *name, uint32_t period_ms, bool auto_reload,
                               osal_timer_cb_t cb, void *arg)
{
    if (!cb) {
        return NULL;
    }
    osal_timer_impl_t *impl = osal_mem_alloc(sizeof(*impl), OSAL_MEM_INTERNAL);
    if (!impl) {
        return NULL;
    }
    impl->cb  = cb;
    impl->arg = arg;
    TimerHandle_t handle = xTimerCreate(name, pdMS_TO_TICKS(period_ms),
                                        auto_reload ? pdTRUE : pdFALSE, impl, timer_trampoline);
    if (!handle) {
        osal_mem_free(impl);
        return NULL;
    }
    return (osal_timer_t)handle;
}

int osal_timer_start(osal_timer_t timer)
{
    if (!timer) {
        return -EINVAL;
    }
    return (xTimerStart((TimerHandle_t)timer, 0) == pdPASS) ? 0 : -ENOSPC;
}

/* The callback itself is the timer's ID: a static timer has no argument, so its storage is
 * the RTOS's StaticTimer_t and nothing else. */
static void static_timer_trampoline(TimerHandle_t t)
{
    osal_timer_cb_t cb = (osal_timer_cb_t)pvTimerGetTimerID(t);
    cb(NULL);
}

osal_timer_t osal_timer_create_static(const char *name, uint32_t period_ms, bool auto_reload,
                                      osal_timer_cb_t cb, osal_static_timer_t *storage)
{
    if (!cb || !storage) {
        return NULL;
    }
    return (osal_timer_t)xTimerCreateStatic(name, pdMS_TO_TICKS(period_ms),
                                            auto_reload ? pdTRUE : pdFALSE, (void *)cb,
                                            static_timer_trampoline, &storage->timer);
}

int osal_timer_start_from_isr(osal_timer_t timer, bool *higher_prio_task_woken)
{
    if (!timer) {
        return -EINVAL;
    }
    BaseType_t woken = pdFALSE;
    BaseType_t ok = xTimerStartFromISR((TimerHandle_t)timer, &woken);
    if (higher_prio_task_woken) {
        *higher_prio_task_woken = (woken == pdTRUE);
    }
    return ok == pdPASS ? 0 : -ENOSPC;
}

/* --- Recursive mutexes ----------------------------------------------------- */

osal_rmutex_t osal_rmutex_create(void)
{
    return (osal_rmutex_t)xSemaphoreCreateRecursiveMutex();
}

int osal_rmutex_lock(osal_rmutex_t mutex, uint32_t timeout_ms)
{
    if (!mutex) {
        return -EINVAL;
    }
    return (xSemaphoreTakeRecursive((SemaphoreHandle_t)mutex, osal_ticks(timeout_ms)) == pdTRUE)
               ? 0 : -ETIMEDOUT;
}

int osal_rmutex_unlock(osal_rmutex_t mutex)
{
    if (!mutex) {
        return -EINVAL;
    }
    return (xSemaphoreGiveRecursive((SemaphoreHandle_t)mutex) == pdTRUE) ? 0 : -EPERM;
}

void osal_rmutex_destroy(osal_rmutex_t mutex)
{
    if (mutex) {
        vSemaphoreDelete((SemaphoreHandle_t)mutex);
    }
}

/* --- Event groups ---------------------------------------------------------- */

osal_evgrp_t osal_evgrp_create(void)
{
    return (osal_evgrp_t)xEventGroupCreate();
}

void osal_evgrp_destroy(osal_evgrp_t group)
{
    if (group) {
        vEventGroupDelete((EventGroupHandle_t)group);
    }
}

int osal_evgrp_set(osal_evgrp_t group, uint32_t bits)
{
    if (!group || (bits & ~OSAL_EVGRP_BITS)) {
        return -EINVAL;
    }
    xEventGroupSetBits((EventGroupHandle_t)group, (EventBits_t)bits);
    return 0;
}

int osal_evgrp_set_from_isr(osal_evgrp_t group, uint32_t bits, bool *higher_prio_task_woken)
{
    if (!group || (bits & ~OSAL_EVGRP_BITS)) {
        return -EINVAL;
    }
    if (!OSAL_PORT_IN_ISR()) {
        /* From a task [C7]: the RTOS's ISR form hands the set to the timer service, so the
         * bits would not be there yet when this returns. */
        xEventGroupSetBits((EventGroupHandle_t)group, (EventBits_t)bits);
        if (higher_prio_task_woken) {
            *higher_prio_task_woken = false;
        }
        return 0;
    }
    BaseType_t woken = pdFALSE;
    BaseType_t ok = xEventGroupSetBitsFromISR((EventGroupHandle_t)group, (EventBits_t)bits, &woken);
    if (higher_prio_task_woken) {
        *higher_prio_task_woken = (woken == pdTRUE);
    }
    return (ok == pdPASS) ? 0 : -ENOSPC;
}

int osal_evgrp_clear(osal_evgrp_t group, uint32_t bits)
{
    if (!group || (bits & ~OSAL_EVGRP_BITS)) {
        return -EINVAL;
    }
    xEventGroupClearBits((EventGroupHandle_t)group, (EventBits_t)bits);
    return 0;
}

int osal_evgrp_get(osal_evgrp_t group, uint32_t *out_bits)
{
    if (!group || !out_bits) {
        return -EINVAL;
    }
    *out_bits = (uint32_t)xEventGroupGetBits((EventGroupHandle_t)group);
    return 0;
}

int osal_evgrp_wait(osal_evgrp_t group, uint32_t bits, bool clear_on_exit,
                    bool wait_all, uint32_t timeout_ms, uint32_t *out_bits)
{
    if (!group || bits == 0 || (bits & ~OSAL_EVGRP_BITS)) {
        return -EINVAL;
    }
    uint32_t got = (uint32_t)xEventGroupWaitBits((EventGroupHandle_t)group, (EventBits_t)bits,
                                                 clear_on_exit ? pdTRUE : pdFALSE,
                                                 wait_all ? pdTRUE : pdFALSE,
                                                 osal_ticks(timeout_ms));
    if (out_bits) {
        *out_bits = got;
    }
    bool met = wait_all ? ((got & bits) == bits) : ((got & bits) != 0);
    return met ? 0 : -ETIMEDOUT;
}

/* --- Microsecond timer ----------------------------------------------------- */

#ifndef OSAL_PORT_HAS_USEC_TIMER

typedef struct {
    TimerHandle_t   handle;
    osal_timer_cb_t cb;
    void           *arg;
} osal_utimer_impl_t;

static void utimer_trampoline(TimerHandle_t t)
{
    const osal_utimer_impl_t *impl = pvTimerGetTimerID(t);
    impl->cb(impl->arg);
}

osal_utimer_t osal_utimer_create(const char *name, osal_timer_cb_t cb, void *arg)
{
    if (!cb) {
        return NULL;
    }
    osal_utimer_impl_t *impl = osal_mem_alloc(sizeof(*impl), OSAL_MEM_INTERNAL);
    if (!impl) {
        return NULL;
    }
    impl->cb  = cb;
    impl->arg = arg;
    impl->handle = xTimerCreate(name, 1, pdFALSE, impl, utimer_trampoline);
    if (!impl->handle) {
        osal_mem_free(impl);
        return NULL;
    }
    return impl;
}

int osal_utimer_stop(osal_utimer_t timer)
{
    if (!timer) {
        return -EINVAL;
    }
    xTimerStop(((osal_utimer_impl_t *)timer)->handle, 0);
    return 0;
}

/* The delay is rounded up to whole ticks: a timer is late, never early [C18]. */
static int utimer_start(osal_utimer_t timer, uint64_t delay_us, UBaseType_t reload)
{
    if (!timer) {
        return -EINVAL;
    }
    uint64_t ticks = (delay_us * configTICK_RATE_HZ + 999999u) / 1000000u;
    if (ticks == 0) {
        ticks = 1;
    }
    if (ticks >= portMAX_DELAY) {
        ticks = portMAX_DELAY - 1;
    }
    vTimerSetReloadMode(((osal_utimer_impl_t *)timer)->handle, reload);
    /* Starts a dormant timer and re-arms a running one. */
    return (xTimerChangePeriod(((osal_utimer_impl_t *)timer)->handle, (TickType_t)ticks, 0) == pdPASS)
               ? 0 : -ENOSPC;
}

int osal_utimer_start_once(osal_utimer_t timer, uint64_t delay_us)
{
    return utimer_start(timer, delay_us, pdFALSE);
}

int osal_utimer_start_periodic(osal_utimer_t timer, uint32_t period_us)
{
    return period_us == 0 ? -EINVAL : utimer_start(timer, period_us, pdTRUE);
}

static void utimer_free(void *impl, uint32_t unused)
{
    (void)unused;
    osal_mem_free(impl);
}

void osal_utimer_destroy(osal_utimer_t timer)
{
    if (!timer) {
        return;
    }
    /* The delete and the free go through the timer service in order, so a callback
     * already running reads the record before it is released. */
    xTimerDelete(((osal_utimer_impl_t *)timer)->handle, portMAX_DELAY);
    xTimerPendFunctionCall(utimer_free, timer, 0, portMAX_DELAY);
}

#endif /* OSAL_PORT_HAS_USEC_TIMER */

/* --- Per-task semaphore, scheduler facts ------------------------------------ */

#ifndef OSAL_PORT_HAS_TASK_SEM

osal_sem_t osal_task_sem(void)
{
    osal_sem_t sem = task_sem_of(NULL);
    if (!sem) {
        sem = osal_sem_create_binary();
        if (sem) {
            vTaskSetThreadLocalStoragePointer(NULL, OSAL_PORT_TLS_INDEX, sem);
        }
    }
    return sem;
}

#endif /* OSAL_PORT_HAS_TASK_SEM */

bool osal_in_isr(void)
{
    return OSAL_PORT_IN_ISR();
}

uint32_t osal_ms_to_ticks(uint32_t ms)
{
    return (ms == OSAL_WAIT_FOREVER) ? OSAL_WAIT_FOREVER : (uint32_t)pdMS_TO_TICKS(ms);
}

uint32_t osal_ticks_to_ms(uint32_t ticks)
{
    return (ticks == OSAL_WAIT_FOREVER) ? OSAL_WAIT_FOREVER
                                        : (uint32_t)((uint64_t)ticks * 1000u / configTICK_RATE_HZ);
}

#ifndef OSAL_PORT_HAS_IDLE_HOOK

static void (*s_idle_hook)(void);

void vApplicationIdleHook(void)
{
    void (*hook)(void) = s_idle_hook;
    if (hook) {
        hook();
    }
}

int osal_idle_hook_register(void (*hook)(void))
{
    if (s_idle_hook) return -EBUSY;
    s_idle_hook = hook;
    return 0;
}

#endif /* OSAL_PORT_HAS_IDLE_HOOK */

uint32_t osal_max_priority(void)
{
    return configMAX_PRIORITIES - 1;
}
