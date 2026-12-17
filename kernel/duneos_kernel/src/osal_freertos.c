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
#include <string.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/timers.h"
#include "esp_heap_caps.h"
#include "esp_system.h"
#include "esp_attr.h"
#include "esp_timer.h"
#include "esp_task_wdt.h"
#include "duneos/twdt_report.h"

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

/* --- Stack overflow hook --------------------------------------------------- */

static osal_stack_overflow_fn s_overflow_handler;

void osal_set_stack_overflow_handler(osal_stack_overflow_fn fn)
{
    s_overflow_handler = fn;
}

/* Called by FreeRTOS from the tick ISR (CONFIG_FREERTOS_CHECK_STACKOVERFLOW_CANARY). */
void vApplicationStackOverflowHook(TaskHandle_t task, char *name)
{
    if (s_overflow_handler && s_overflow_handler((osal_task_t)task, name)) {
        return;
    }
    esp_system_abort("kernel task stack overflow");
}

/* --- Timers ---------------------------------------------------------------- */

typedef struct {
    TimerHandle_t   handle;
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
    osal_timer_impl_t *impl = heap_caps_malloc(sizeof(*impl),
                                               MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    if (!impl) {
        return NULL;
    }
    impl->cb  = cb;
    impl->arg = arg;
    impl->handle = xTimerCreate(name, pdMS_TO_TICKS(period_ms),
                                auto_reload ? pdTRUE : pdFALSE, impl, timer_trampoline);
    if (!impl->handle) {
        heap_caps_free(impl);
        return NULL;
    }
    return impl;
}

int osal_timer_start(osal_timer_t timer)
{
    if (!timer) {
        return -EINVAL;
    }
    return (xTimerStart(((osal_timer_impl_t *)timer)->handle, 0) == pdPASS) ? 0 : -ENOSPC;
}

/* --- Memory ---------------------------------------------------------------- */

/* MALLOC_CAP_EXEC is never combined with MALLOC_CAP_8BIT: IRAM only takes
 * 32-bit accesses (the loader writes it through its DRAM alias). */
static uint32_t mem_caps(uint32_t flags)
{
    switch (flags) {
    case OSAL_MEM_EXTERNAL:
#ifdef CONFIG_SPIRAM
        return MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT;
#else
        return MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT;
#endif
    case OSAL_MEM_EXEC: return MALLOC_CAP_EXEC;
    case OSAL_MEM_DMA:  return MALLOC_CAP_DMA;
    case OSAL_MEM_ANY:  return MALLOC_CAP_DEFAULT;
    case OSAL_MEM_BYTE: return MALLOC_CAP_8BIT;
    case OSAL_MEM_INTERNAL:
    default:            return MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT;
    }
}

void *osal_mem_alloc(size_t size, uint32_t flags)
{
    if (!osal_mem_class_valid(flags)) {
        return NULL;
    }
    return heap_caps_malloc(size, mem_caps(flags));
}

void *osal_mem_calloc(size_t n, size_t size, uint32_t flags)
{
    if (!osal_mem_class_valid(flags)) {
        return NULL;
    }
    return heap_caps_calloc(n, size, mem_caps(flags));
}

void *osal_mem_realloc(void *ptr, size_t size, uint32_t flags)
{
    if (!osal_mem_class_valid(flags)) {
        return NULL;
    }
    return heap_caps_realloc(ptr, size, mem_caps(flags));
}

void *osal_mem_aligned_alloc(size_t align, size_t size, uint32_t flags)
{
    if (!osal_mem_class_valid(flags)) {
        return NULL;
    }
    return heap_caps_aligned_alloc(align, size, mem_caps(flags));
}

void osal_mem_free(void *ptr)
{
    heap_caps_free(ptr);
}

void osal_mem_info(uint32_t flags, osal_mem_info_t *out)
{
    multi_heap_info_t in;
    if (!osal_mem_class_valid(flags)) {
        memset(out, 0, sizeof(*out));
        return;
    }
    heap_caps_get_info(&in, mem_caps(flags));
    out->total_free      = in.total_free_bytes;
    out->total_allocated = in.total_allocated_bytes;
    out->largest_free    = in.largest_free_block;
    out->min_free        = in.minimum_free_bytes;
}

/* --- Task-watchdog record (TWDT-01 D1) -------------------------------------- */

/*
 * The task-watchdog interrupt calls esp_task_wdt_isr_user_handler() once it has
 * decided to panic and before it does (IDF v6.0.1, task_wdt/task_wdt.c). It runs
 * in interrupt context on a wedged system: no lock, no heap, no klog, only reads
 * into an RTC_NOINIT record that the next boot formats (duneos_boot.c).
 */
static RTC_NOINIT_ATTR twdt_record_t s_twdt_record;

typedef struct { twdt_record_t *rec; bool name_next; } twdt_collect_t;

/* print_triggered_tasks hands over text fragments: a name follows a "\n - " one. */
static void twdt_collect_fragment(void *opaque, const char *msg)
{
    twdt_collect_t *c = opaque;
    if (c->name_next) twdt_record_add_starved(c->rec, msg);
    c->name_next = (strcmp(msg, "\n - ") == 0);
}

void esp_task_wdt_isr_user_handler(void)
{
    twdt_record_t *r = &s_twdt_record;
    twdt_record_begin(r, (uint32_t)(esp_timer_get_time() / 1000));

    twdt_collect_t c = { r, false };
    int cpus = 0;
    esp_task_wdt_print_triggered_tasks(twdt_collect_fragment, &c, &cpus);

    for (int cpu = 0; cpu < TWDT_CPUS && cpu < CONFIG_FREERTOS_NUMBER_OF_CORES; cpu++) {
        TaskHandle_t t = xTaskGetCurrentTaskHandleForCore(cpu);
        if (!t) continue;
        twdt_record_set_cpu(r, cpu, pcTaskGetName(t),
                            (uint8_t)uxTaskPriorityGetFromISR(t), TWDT_NO_PRIO);
    }
    twdt_record_seal(r);
}

bool twdt_hook_take_boot_line(char *buf, size_t len)
{
    twdt_record_t rec;
    if (!twdt_record_take(&s_twdt_record, &rec)) return false;
    twdt_record_format(&rec, buf, len);
    return true;
}
