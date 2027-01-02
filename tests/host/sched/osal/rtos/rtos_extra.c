/* FreeRTOS's software timers, event groups and thread-local pointer over dsched: no caller in the images needs them, but
 * osal_freertos.c does, and with them its whole suite runs over the adapter. */
#include "rtos_internal.h"

/* --- Event groups ---------------------------------------------------------------------------- */

struct EventGroupDef_t { dsched_evgrp_t g; };

EventGroupHandle_t xEventGroupCreate(void)
{
    EventGroupHandle_t h = pvPortMalloc(sizeof *h);
    if (h != NULL) {
        dsched_evgrp_init(&h->g);
    }
    return h;
}

void vEventGroupDelete(EventGroupHandle_t h)
{
    dsched_evgrp_deinit(&h->g);
    vPortFree(h);
}

EventBits_t xEventGroupSetBits(EventGroupHandle_t h, const EventBits_t bits)
{
    dsched_evgrp_set(&h->g, bits, NULL);
    return dsched_evgrp_get(&h->g);
}

EventBits_t xEventGroupClearBits(EventGroupHandle_t h, const EventBits_t bits)
{
    EventBits_t before = dsched_evgrp_get(&h->g);
    dsched_evgrp_clear(&h->g, bits);
    return before;
}

EventBits_t xEventGroupWaitBits(EventGroupHandle_t h, const EventBits_t bits, const BaseType_t clear,
                                const BaseType_t all, TickType_t ticks)
{
    uint32_t got = 0;
    dsched_evgrp_wait(&h->g, bits, clear != pdFALSE, all != pdFALSE, rtos_us(ticks), &got);
    return got;
}

#if ( INCLUDE_xTimerPendFunctionCall == 1 )
BaseType_t xEventGroupSetBitsFromISR(EventGroupHandle_t h, const EventBits_t bits, BaseType_t *flag)
{
    bool woke = false;
    dsched_evgrp_set(&h->g, bits, &woke);
    if (flag != NULL && woke) {
        *flag = pdTRUE;
    }
    return pdPASS;
}
#endif

/* --- Timers ---------------------------------------------------------------------------------- */

struct tmrTimerControl {
    dsched_timer_t          t;
    void                   *id;
    TimerCallbackFunction_t cb;
    TickType_t              period;
    uint8_t                 reload;
    uint8_t                 owned;
};

static void timer_fire(void *arg)
{
    TimerHandle_t h = arg;
    h->cb(h);
}

static TimerHandle_t timer_init(TimerHandle_t h, bool owned, TickType_t period, BaseType_t reload, void *id,
                                TimerCallbackFunction_t cb)
{
    if (h != NULL) {
        h->period = period;
        h->id = id;
        h->cb = cb;
        h->reload = reload != pdFALSE;
        h->owned = owned;
        dsched_timer_init(&h->t, timer_fire, h);
    }
    return h;
}

TimerHandle_t xTimerCreate(const char *const name, const TickType_t period, const BaseType_t reload, void *const id,
                           TimerCallbackFunction_t cb)
{
    (void)name;
    return timer_init(pvPortMalloc(sizeof(struct tmrTimerControl)), true, period, reload, id, cb);
}

_Static_assert(sizeof(struct tmrTimerControl) <= sizeof(StaticTimer_t), "a timer does not fit the caller's storage");

TimerHandle_t xTimerCreateStatic(const char *const name, const TickType_t period, const BaseType_t reload,
                                 void *const id, TimerCallbackFunction_t cb, StaticTimer_t *storage)
{
    (void)name;
    return timer_init((TimerHandle_t)storage, false, period, reload, id, cb);
}

void *pvTimerGetTimerID(const TimerHandle_t h)
{
    return h->id;
}

static BaseType_t command(TimerHandle_t h, BaseType_t cmd, TickType_t value)
{
    switch (cmd) {
    case tmrCOMMAND_CHANGE_PERIOD:
    case tmrCOMMAND_CHANGE_PERIOD_FROM_ISR:
        h->period = value;
        break;
    case tmrCOMMAND_STOP:
    case tmrCOMMAND_STOP_FROM_ISR:
        dsched_timer_stop(&h->t);
        return pdPASS;
    case tmrCOMMAND_DELETE:
        while (dsched_timer_stop(&h->t) == -DSCHED_EBUSY) {
            dsched_sleep_us(1000);
        }
        if (h->owned) {
            vPortFree(h);
        }
        return pdPASS;
    default:
        break;
    }
    uint64_t us = rtos_us(h->period);
    return dsched_timer_start(&h->t, us, h->reload ? (uint32_t)us : 0u) == 0 ? pdPASS : pdFAIL;
}

BaseType_t xTimerGenericCommandFromTask(TimerHandle_t h, const BaseType_t cmd, const TickType_t value,
                                        BaseType_t *const flag, const TickType_t ticks)
{
    (void)flag;
    (void)ticks;
    return command(h, cmd, value);
}

BaseType_t xTimerGenericCommandFromISR(TimerHandle_t h, const BaseType_t cmd, const TickType_t value,
                                       BaseType_t *const flag, const TickType_t ticks)
{
    (void)flag;
    (void)ticks;
    return command(h, cmd, value);
}

void vTimerSetReloadMode(TimerHandle_t h, const BaseType_t reload)
{
    h->reload = reload != pdFALSE;
}

/* osal_freertos.c orders the free of a timer behind its delete, which here waits for the callback itself. */
BaseType_t xTimerPendFunctionCall(PendedFunction_t fn, void *a, uint32_t b, TickType_t ticks)
{
    (void)ticks;
    fn(a, b);
    return pdPASS;
}

/* --- Thread-local pointer --------------------------------------------------------------------- */

void *pvTaskGetThreadLocalStoragePointer(TaskHandle_t h, BaseType_t index)
{
    const osal_task_local_t *l = osal_task_local(h != NULL ? (osal_task_t)h : osal_task_current());
    return l != NULL && index == 0 ? l->tls : NULL;
}

void vTaskSetThreadLocalStoragePointer(TaskHandle_t h, BaseType_t index, void *value)
{
    osal_task_local_t *l = osal_task_local(h != NULL ? (osal_task_t)h : osal_task_current());
    configASSERT(l != NULL && index == 0);
    l->tls = value;
}
