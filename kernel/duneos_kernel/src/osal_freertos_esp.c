/*
 * osal_freertos_esp.c — the FreeRTOS OSAL backend, Espressif part (Phase 26, ADR 050,
 * ADR 078): what ESP-IDF's FreeRTOS fork and its SDK add to the standard API of
 * osal_freertos.c — esp_timer, the idle-hook table and the pthread key list. Only this
 * file and the ESP-IDF flavour of the backend headers name the Espressif-only FreeRTOS
 * identifiers. What does not depend on the scheduler is in osal_esp_idf.c.
 */
#include "duneos/osal.h"
#include "duneos/osal_freertos_port.h"

#include <errno.h>
#include <pthread.h>

#include "esp_pthread.h"
#include "esp_attr.h"
#include "esp_timer.h"
#include "esp_freertos_hooks.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "duneos/twdt_report.h"

/* --- Microsecond timer ----------------------------------------------------- */

/* The handle is esp_timer's own: a record of ours, freed by a destroy, could still be read by the
 * callback the timer task is about to run. */
osal_utimer_t osal_utimer_create(const char *name, osal_timer_cb_t cb, void *arg)
{
    if (!cb) {
        return NULL;
    }
    const esp_timer_create_args_t args = {
        .callback = cb,
        .arg      = arg,
        .name     = name,
    };
    esp_timer_handle_t handle = NULL;
    return esp_timer_create(&args, &handle) == ESP_OK ? (osal_utimer_t)handle : NULL;
}

int osal_utimer_stop(osal_utimer_t timer)
{
    if (!timer) {
        return -EINVAL;
    }
    esp_timer_stop((esp_timer_handle_t)timer);
    return 0;
}

int osal_utimer_start_once(osal_utimer_t timer, uint64_t delay_us)
{
    if (!timer) {
        return -EINVAL;
    }
    esp_timer_stop((esp_timer_handle_t)timer);
    return (esp_timer_start_once((esp_timer_handle_t)timer, delay_us) == ESP_OK) ? 0 : -ENOSPC;
}

int osal_utimer_start_periodic(osal_utimer_t timer, uint32_t period_us)
{
    if (!timer || period_us == 0) {
        return -EINVAL;
    }
    esp_timer_stop((esp_timer_handle_t)timer);
    return (esp_timer_start_periodic((esp_timer_handle_t)timer, period_us) == ESP_OK) ? 0 : -ENOSPC;
}

void osal_utimer_destroy(osal_utimer_t timer)
{
    if (timer) {
        esp_timer_stop((esp_timer_handle_t)timer);
        esp_timer_delete((esp_timer_handle_t)timer);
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

/* --- Task-watchdog record ---------------------------------------------------- */

const char *osal_running_task(int cpu, uint8_t *prio)
{
    TaskHandle_t t = xTaskGetCurrentTaskHandleForCore(cpu);
    if (!t) {
        return NULL;
    }
    *prio = (uint8_t)uxTaskPriorityGetFromISR(t);
    return pcTaskGetName(t);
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
