/*
 * osal_freertos.c — on-target OSAL backend (Phase 26, ADR 050).
 *
 * Each function is a thin, mechanical 1:1 pass-through to the FreeRTOS/esp
 * call named in the SPEC-osal primitive↔FreeRTOS map. No policy lives here:
 * scheduler choice, priorities and affinity are the caller's, the arch HAL
 * owns time. Return values follow ADR 001 (0 / -errno).
 *
 * The hot-/boot-path wrappers (delay, uptime, yield, critical sections, panic
 * print) are static inline in duneos/osal.h to avoid adding a stack frame on
 * paths the LEG-37 lesson flags; they are intentionally absent from this file.
 */
#include "duneos/osal.h"

#include <errno.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "esp_heap_caps.h"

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
        const uint32_t caps = cfg->use_psram_stack ? MALLOC_CAP_SPIRAM
                                                    : (MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
        tcb   = heap_caps_malloc(sizeof(StaticTask_t), caps);
        /* Xtensa CALL0/CALL8 ABI requires a 16-byte-aligned stack base. */
        stack = heap_caps_aligned_alloc(16, cfg->stack_size, caps);
        if (!tcb || !stack) {
            heap_caps_free(tcb);
            heap_caps_free(stack);
            return -ENOMEM;
        }
    }

    /* IDF v6+: the stack-depth argument is in BYTES, not words — matching the
     * board-validated supervisor.c path (see its launch comment). */
    const uint32_t depth = cfg->stack_size;

    TaskHandle_t handle;
    if (cfg->core_id == OSAL_CORE_ANY) {
        handle = xTaskCreateStatic(cfg->func, cfg->name, depth, cfg->arg,
                                   cfg->priority, stack, tcb);
    } else {
        handle = xTaskCreateStaticPinnedToCore(cfg->func, cfg->name, depth, cfg->arg,
                                               cfg->priority, stack, tcb,
                                               (BaseType_t)cfg->core_id);
    }

    if (!handle) {
        if (owns_alloc) {
            heap_caps_free(tcb);
            heap_caps_free(stack);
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
    /* IDF v6+: stack-depth argument is in BYTES (see osal_task_create_static). */
    const uint32_t depth = cfg->stack_size;

    BaseType_t ok;
    if (cfg->core_id == OSAL_CORE_ANY) {
        ok = xTaskCreate(cfg->func, cfg->name, depth, cfg->arg,
                         cfg->priority, &handle);
    } else {
        ok = xTaskCreatePinnedToCore(cfg->func, cfg->name, depth, cfg->arg,
                                     cfg->priority, &handle, (BaseType_t)cfg->core_id);
    }

    if (ok != pdPASS || !handle) {
        return -ENOMEM;
    }

    if (out_handle) {
        *out_handle = handle;
    }
    return 0;
}

void osal_task_delete(osal_task_t handle)
{
    vTaskDelete((TaskHandle_t)handle);
}

void osal_task_suspend(osal_task_t handle)
{
    vTaskSuspend((TaskHandle_t)handle);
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

int osal_queue_send_from_isr(osal_queue_t queue, const void *item,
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

void osal_queue_destroy(osal_queue_t queue)
{
    if (queue) {
        vQueueDelete((QueueHandle_t)queue);
    }
}
