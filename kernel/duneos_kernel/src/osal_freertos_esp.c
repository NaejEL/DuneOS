/*
 * osal_freertos_esp.c — the FreeRTOS OSAL backend, Espressif part (Phase 26, ADR 050,
 * ADR 078): what ESP-IDF's FreeRTOS fork and its SDK add to the standard API of
 * osal_freertos.c — the capability heap, esp_timer, the idle-hook table,
 * the pthread key list and the task-watchdog record. Only this file and the ESP-IDF
 * flavour of the backend headers name the Espressif-only FreeRTOS identifiers.
 */
#include "duneos/osal.h"
#include "duneos/osal_freertos_port.h"

#include <errno.h>
#include <pthread.h>
#include <string.h>

#include "esp_heap_caps.h"
#include "esp_pthread.h"
#include "esp_attr.h"
#include "esp_timer.h"
#include "esp_task_wdt.h"
#include "esp_freertos_hooks.h"
#include "duneos/twdt_report.h"

/* --- Microsecond one-shot timer -------------------------------------------- */

typedef struct {
    esp_timer_handle_t handle;
    osal_timer_cb_t    cb;
    void              *arg;
} osal_utimer_impl_t;

static void utimer_trampoline(void *raw)
{
    const osal_utimer_impl_t *impl = raw;
    impl->cb(impl->arg);
}

osal_utimer_t osal_utimer_create(const char *name, osal_timer_cb_t cb, void *arg)
{
    if (!cb) {
        return NULL;
    }
    osal_utimer_impl_t *impl = heap_caps_calloc(1, sizeof(*impl),
                                                MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    if (!impl) {
        return NULL;
    }
    impl->cb  = cb;
    impl->arg = arg;
    const esp_timer_create_args_t args = {
        .callback = utimer_trampoline,
        .arg      = impl,
        .name     = name,
    };
    if (esp_timer_create(&args, &impl->handle) != ESP_OK) {
        heap_caps_free(impl);
        return NULL;
    }
    return impl;
}

int osal_utimer_stop(osal_utimer_t timer)
{
    if (!timer) {
        return -EINVAL;
    }
    esp_timer_stop(((osal_utimer_impl_t *)timer)->handle);
    return 0;
}

int osal_utimer_start_once(osal_utimer_t timer, uint64_t delay_us)
{
    if (!timer) {
        return -EINVAL;
    }
    osal_utimer_impl_t *impl = timer;
    esp_timer_stop(impl->handle);
    return (esp_timer_start_once(impl->handle, delay_us) == ESP_OK) ? 0 : -ENOSPC;
}

void osal_utimer_destroy(osal_utimer_t timer)
{
    if (timer) {
        osal_utimer_impl_t *impl = timer;
        esp_timer_stop(impl->handle);
        esp_timer_delete(impl->handle);
        heap_caps_free(impl);
    }
}

/* --- Priority donation across cores (C10, ADR 050) --------------------------- */

#if CONFIG_FREERTOS_NUMBER_OF_CORES > 1
#ifdef CONFIG_DUNEOS_DIAG_OSAL_CONFORMANCE
volatile bool osal_freertos_diag_delete_stops_first = true;
#endif
#endif

#if CONFIG_FREERTOS_NUMBER_OF_CORES > 1
#ifdef CONFIG_DUNEOS_DIAG_OSAL_CONFORMANCE
/* The conformance runner's seeded fault: the donation happens, the other core is not asked. */
volatile bool osal_freertos_diag_boost_yield = true;
#define BOOST_YIELD_ENABLED() osal_freertos_diag_boost_yield
#else
#define BOOST_YIELD_ENABLED() true
#endif

BaseType_t __real_xTaskPriorityInherit(TaskHandle_t const holder);

/*
 * ESP-IDF's xTaskPriorityInherit() (tasks.c) raises a mutex holder to its waiter's priority and
 * moves it to the new ready list, but asks no core to switch: vTaskPrioritySet, resume and
 * unblock go through prvIsYieldRequiredSMP, this does not. A holder that a lower-priority task
 * than the waiter's keeps off its own core stays there until that task blocks, which for a task
 * that never does is for good (a core's tick only rotates tasks of the running one's priority).
 *
 * xQueueSemaphoreTake is the one caller and runs it with the waiter awake, the queue lock held and
 * the holder known to hold the mutex; --wrap sends that call here (kernel CMakeLists.txt), so
 * every mutex of the system gets the missing request, ESP-IDF's own included: the donation is made
 * by the RTOS, then each other core that could run the holder and runs something of lower priority
 * is asked to choose again. The waiter's own core needs no request: the wait that follows
 * switches it. In flash like its caller (CONFIG_FREERTOS_IN_IRAM is off): a task never blocks on
 * a mutex with the cache off.
 *
 * It can go when the RTOS asks the core itself: the clause C10 test (a waiter boosts a holder
 * starved on the holder's core) then passes with the request removed.
 */
BaseType_t __wrap_xTaskPriorityInherit(TaskHandle_t const holder)
{
    const BaseType_t inherited = __real_xTaskPriorityInherit(holder);

    if (inherited != pdTRUE || holder == NULL || !BOOST_YIELD_ENABLED()
        || eTaskGetState(holder) != eReady) {
        return inherited;
    }
    const UBaseType_t prio = uxTaskPriorityGet(holder);
    const BaseType_t  pin  = xTaskGetCoreID(holder);
    const TaskHandle_t self = xTaskGetCurrentTaskHandle();
    for (BaseType_t core = 0; core < (BaseType_t)OSAL_NUM_CORES; core++) {
        if (pin != tskNO_AFFINITY && pin != core) {
            continue;
        }
        const TaskHandle_t running = xTaskGetCurrentTaskHandleForCore(core);
        if (running && running != self && running != holder && uxTaskPriorityGet(running) < prio) {
            portYIELD_CORE(core);
        }
    }
    return inherited;
}
#endif /* CONFIG_FREERTOS_NUMBER_OF_CORES > 1 */

/* --- Per-task semaphore ----------------------------------------------------- */

static pthread_key_t  s_task_sem_key;
static pthread_once_t s_task_sem_once = PTHREAD_ONCE_INIT;
static bool           s_task_sem_key_ok;

#ifdef CONFIG_DUNEOS_DIAG_OSAL_CONFORMANCE
static volatile unsigned s_task_sem_released;

/* The conformance runner's probe (src/diag/osal_conformance_target.c). */
unsigned osal_freertos_task_sem_released(void)
{
    return s_task_sem_released;
}
#endif

static void task_sem_free(void *sem)
{
    osal_sem_destroy(sem);
#ifdef CONFIG_DUNEOS_DIAG_OSAL_CONFORMANCE
    s_task_sem_released++;
#endif
}

static void task_sem_key_init(void)
{
    s_task_sem_key_ok = (pthread_key_create(&s_task_sem_key, task_sem_free) == 0);
}

osal_sem_t osal_task_sem(void)
{
    pthread_once(&s_task_sem_once, task_sem_key_init);
    if (!s_task_sem_key_ok) {
        return NULL;
    }
    osal_sem_t sem = pthread_getspecific(s_task_sem_key);
    if (!sem) {
        sem = osal_sem_create_binary();
        if (sem && pthread_setspecific(s_task_sem_key, sem) != 0) {
            osal_sem_destroy(sem);
            sem = NULL;
        }
    }
    return sem;
}

/* --- Idle hook -------------------------------------------------------------- */

static void (*s_idle_hook)(void);

static bool idle_hook_trampoline(void)
{
    s_idle_hook();
    return true;
}

int osal_idle_hook_register(void (*hook)(void))
{
    if (s_idle_hook) return -EBUSY;
    s_idle_hook = hook;
    if (esp_register_freertos_idle_hook_for_cpu(idle_hook_trampoline, 0) != ESP_OK) {
        s_idle_hook = NULL;
        return -ENOSPC;
    }
    return 0;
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

/* --- Thread placement -------------------------------------------------------- */

uint32_t osal_core_count(void)
{
    return configNUMBER_OF_CORES;
}

int osal_thread_place_next(int prio, int core)
{
    esp_pthread_cfg_t cfg = esp_pthread_get_default_config();
    if (prio > 0) cfg.prio = (size_t)prio;
    cfg.pin_to_core = core;
    return esp_pthread_set_cfg(&cfg) == ESP_OK ? 0 : -ENOMEM;
}

/* esp_pthread_set_cfg refuses NULL and updates the block it already made: the default config is
 * what a task with no block gets, so this restores the behaviour without a second allocation. */
void osal_thread_place_clear(void)
{
    esp_pthread_cfg_t cfg = esp_pthread_get_default_config();
    (void)esp_pthread_set_cfg(&cfg);
}
