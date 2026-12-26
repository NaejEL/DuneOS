/*
 * osal_esp_idf.c — what the OSAL takes from ESP-IDF whatever the scheduler: the capability heap and the record of the
 * task watchdog. The FreeRTOS calls of the record are answered by either `freertos` component.
 */
#include "duneos/osal.h"

#include <string.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_attr.h"
#include "esp_heap_caps.h"
#include "esp_task_wdt.h"
#include "esp_timer.h"
#include "duneos/twdt_report.h"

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
