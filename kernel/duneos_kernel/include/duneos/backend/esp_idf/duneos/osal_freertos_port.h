/*
 * duneos/osal_freertos_port.h — what the standard-API FreeRTOS backend
 * (src/osal_freertos.c) takes from its port, here ESP-IDF's FreeRTOS.
 *
 * A port supplies this header, the matching duneos/osal_backend.h and the functions
 * declared at the bottom. The standard part includes the RTOS headers only through it,
 * because ESP-IDF spells them freertos/FreeRTOS.h and upstream spells them FreeRTOS.h.
 */
#pragma once

#include "duneos/osal.h"

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/timers.h"
#include "freertos/event_groups.h"
#include "esp_attr.h"
#include "esp_system.h"
#include "duneos/klog.h"

/* Stack depth argument of the create calls: IDF v6 counts BYTES, upstream counts
 * StackType_t words. */
#define OSAL_PORT_STACK_DEPTH(bytes) ((uint32_t)(bytes))

#define OSAL_PORT_IN_ISR() (xPortInIsrContext() != 0)

/* The WiFi blob's interrupt runs while flash is written, and it sends to a queue. */
#define OSAL_PORT_ISR_ATTR IRAM_ATTR

/* The stack-overflow hook ran and nothing handled it. */
#define OSAL_PORT_ABORT(msg) esp_system_abort(msg)

#if CONFIG_FREERTOS_NUMBER_OF_CORES > 1
#define OSAL_PORT_MULTICORE 1
#else
#define OSAL_PORT_MULTICORE 0
#endif

/* The Espressif part (osal_freertos_esp.c) owns these, so the standard part does not. */
#define OSAL_PORT_HAS_USEC_TIMER 1   /* osal_utimer_* on esp_timer */
#define OSAL_PORT_HAS_IDLE_HOOK  1   /* osal_idle_hook_register on the IDF hook table */
#define OSAL_PORT_HAS_TASK_SEM   1   /* osal_task_sem on the pthread key list */

#if OSAL_PORT_MULTICORE
/* True while `h` is the task another core is running (C20). The caller's own core is
 * not asked: the caller is the task that runs on it. */
static inline bool osal_port_task_runs_elsewhere(TaskHandle_t h)
{
    const BaseType_t me = xPortGetCoreID();
    for (BaseType_t core = 0; core < (BaseType_t)OSAL_NUM_CORES; core++) {
        if (core != me && xTaskGetCurrentTaskHandleForCore(core) == h) return true;
    }
    return false;
}

/* C20 on two cores: vTaskSuspend of a task another core runs only asks that core to switch
 * away, and a victim spinning for the kernel lock inside vTaskDelay or a queue wait puts
 * itself back on a delayed list after the suspend (prvAddCurrentTaskToDelayedList guards
 * only the termination list). So the settle loop waits for the task to leave every core,
 * then suspends again until it reads eSuspended, bounded: a task that keeps escaping is
 * reported, never waited on for good. */
#define OSAL_PORT_SETTLE_ROUNDS 1000
static inline void osal_port_task_settle_suspended(TaskHandle_t h)
{
    for (int round = 0; round < OSAL_PORT_SETTLE_ROUNDS; round++) {
        while (osal_port_task_runs_elsewhere(h)) taskYIELD();
        if (eTaskGetState(h) == eSuspended) return;
        vTaskSuspend(h);
    }
    klog_w("duneos/osal", "task '%s' is not suspended after %d rounds", pcTaskGetName(h),
           OSAL_PORT_SETTLE_ROUNDS);
}
_Static_assert(OSAL_PORT_SETTLE_ROUNDS > 0, "the settle loop must run at least once");
#define OSAL_PORT_TASK_SETTLE_SUSPENDED(h) osal_port_task_settle_suspended(h)

#ifdef CONFIG_DUNEOS_DIAG_OSAL_CONFORMANCE
/* The conformance runner's seeded fault: a delete that does not stop the victim first. */
extern volatile bool osal_freertos_diag_delete_stops_first;
#define OSAL_PORT_DELETE_STOPS_FIRST() (osal_freertos_diag_delete_stops_first)
#else
#define OSAL_PORT_DELETE_STOPS_FIRST() true
#endif

/* Create a task pinned to `cfg->core_id` (valid, not OSAL_CORE_ANY). NULL on failure.
 * Forced inline (-Os would not): task creation gains no call frame. */
static inline __attribute__((always_inline)) TaskHandle_t osal_port_task_create_pinned(const osal_task_config_t *cfg)
{
    TaskHandle_t handle = NULL;
    BaseType_t ok = xTaskCreatePinnedToCore(cfg->func, cfg->name,
                                            OSAL_PORT_STACK_DEPTH(cfg->stack_size), cfg->arg,
                                            cfg->priority, &handle, (BaseType_t)cfg->core_id);
    return ok == pdPASS ? handle : NULL;
}

static inline __attribute__((always_inline)) TaskHandle_t
osal_port_task_create_static_pinned(const osal_task_config_t *cfg, StackType_t *stack,
                                    StaticTask_t *tcb)
{
    return xTaskCreateStaticPinnedToCore(cfg->func, cfg->name,
                                         OSAL_PORT_STACK_DEPTH(cfg->stack_size), cfg->arg,
                                         cfg->priority, stack, tcb, (BaseType_t)cfg->core_id);
}
#endif
