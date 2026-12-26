/* FreeRTOS's tasks, notifications, delays and event lists over dsched. A task is the OSAL's: osal_dsched.c makes and
 * frees it, and a TaskHandle_t is an osal_task_t. */
#include "rtos_internal.h"

enum { NOTE_NONE, NOTE_WAITING, NOTE_RECEIVED };

static dsched_task_t *task_of(TaskHandle_t h)
{
    return h != NULL ? (dsched_task_t *)h : dsched_current();
}

/* --- Create, delete, stop -------------------------------------------------------------------- */

/* FreeRTOS's highest priority is the inter-core call's: it stays above everything the kernel makes, the radio too. */
static uint8_t osal_prio(UBaseType_t prio)
{
    return prio >= configMAX_PRIORITIES - 1u ? (uint8_t)osal_max_priority() : (uint8_t)prio;
}

static BaseType_t create(TaskFunction_t code, const char *name, uint32_t bytes, void *arg, UBaseType_t prio,
                         TaskHandle_t *out, int core)
{
    const osal_task_config_t cfg = {
        .name = name, .func = code, .arg = arg, .stack_size = bytes, .priority = osal_prio(prio), .core_id = core,
    };
    rtos_ready();
    return osal_task_create(&cfg, (osal_task_t *)out) == 0 ? pdPASS : errCOULD_NOT_ALLOCATE_REQUIRED_MEMORY;
}

#ifdef ESP_PLATFORM
BaseType_t xTaskCreatePinnedToCore(TaskFunction_t code, const char *const name, const configSTACK_DEPTH_TYPE depth,
                                   void *const arg, UBaseType_t prio, TaskHandle_t *const out, const BaseType_t core)
{
    return create(code, name, depth * sizeof(StackType_t), arg, prio, out,
                  core == tskNO_AFFINITY ? OSAL_CORE_ANY : (int)core);
}
#else
BaseType_t xTaskCreate(TaskFunction_t code, const char *const name, const configSTACK_DEPTH_TYPE depth,
                       void *const arg, UBaseType_t prio, TaskHandle_t *const out)
{
    return create(code, name, (uint32_t)(depth * sizeof(StackType_t)), arg, prio, out, OSAL_CORE_ANY);
}

/* No component of the image gives FreeRTOS a task's storage, so only the PC tests need this call. */
_Static_assert(sizeof(osal_static_tcb_t) <= sizeof(StaticTask_t), "a task does not fit the caller's static storage");

TaskHandle_t xTaskCreateStatic(TaskFunction_t code, const char *const name, const configSTACK_DEPTH_TYPE depth,
                               void *const arg, UBaseType_t prio, StackType_t *const stack, StaticTask_t *const tcb)
{
    const osal_task_config_t cfg = {
        .name = name, .func = code, .arg = arg, .stack_size = (uint32_t)(depth * sizeof(StackType_t)),
        .priority = osal_prio(prio), .core_id = OSAL_CORE_ANY, .static_stack = stack,
        .static_tcb = (osal_static_tcb_t *)tcb,
    };
    osal_task_t t = NULL;
    return osal_task_create_static(&cfg, &t) == 0 ? (TaskHandle_t)t : NULL;
}
#endif

void vTaskDelete(TaskHandle_t h)
{
    osal_task_delete(h);
}

void vTaskSuspend(TaskHandle_t h)
{
    osal_task_suspend(h);
}

void vTaskResume(TaskHandle_t h)
{
    osal_task_resume(h);
}

/* --- Facts ----------------------------------------------------------------------------------- */

TaskHandle_t RTOS_ISR xTaskGetCurrentTaskHandle(void)
{
    return (TaskHandle_t)dsched_current();
}

eTaskState eTaskGetState(TaskHandle_t h)
{
    dsched_irq_t s = dsched_lock();
    const dsched_task_t *t = (const dsched_task_t *)h;
    eTaskState r;
    switch (t->state) {
    case DSCHED_ST_READY:     r = t->on_core != 0u ? eRunning : eReady; break;
    case DSCHED_ST_BLOCKED:   r = eBlocked; break;
    case DSCHED_ST_SUSPENDED: r = eSuspended; break;
    default:                  r = eDeleted; break;
    }
    dsched_unlock(s);
    return r;
}

UBaseType_t RTOS_ISR uxTaskPriorityGetFromISR(const TaskHandle_t h)
{
    unsigned level = task_of(h)->base;
    return level <= DSCHED_LEVEL_ORDINARY ? 0u : level - 1u;
}

UBaseType_t uxTaskPriorityGet(const TaskHandle_t h)
{
    return uxTaskPriorityGetFromISR(h);
}

UBaseType_t uxTaskGetStackHighWaterMark(TaskHandle_t h)
{
    return osal_task_stack_high_water(h) / sizeof(StackType_t);
}

char *pcTaskGetName(TaskHandle_t h)
{
    static char idle[][6] = { "IDLE0", "IDLE1" };
    dsched_task_t *t = task_of(h);
    return t == NULL ? "?" : (t->flags & DSCHED_TF_IDLE) != 0u ? idle[t->home] : (char *)t->name;
}

#ifdef ESP_PLATFORM
TaskHandle_t RTOS_ISR xTaskGetCurrentTaskHandleForCore(BaseType_t core)
{
    return (TaskHandle_t)__atomic_load_n(&dsched_g.core[core].cur, __ATOMIC_RELAXED);
}

TaskHandle_t xTaskGetIdleTaskHandleForCore(BaseType_t core)
{
    return (TaskHandle_t)&dsched_g.core[core].idle;
}

/* The core a task must stay on, or none. */
BaseType_t xTaskGetCoreID(TaskHandle_t h)
{
    const dsched_task_t *t = task_of(h);
    return (t->allowed & (t->allowed - 1u)) == 0u ? (BaseType_t)__builtin_ctz(t->allowed) : tskNO_AFFINITY;
}
#endif

/* --- Thread-local pointers ------------------------------------------------------------------- */

void *pvTaskGetThreadLocalStoragePointer(TaskHandle_t h, BaseType_t index)
{
    const osal_task_local_t *l = osal_task_local(task_of(h));
    return l != NULL && index == 0 ? l->tls : NULL;
}

void vTaskSetThreadLocalStoragePointerAndDelCallback(TaskHandle_t h, BaseType_t index, void *value,
                                                     void (*del)(int, void *))
{
    osal_task_local_t *l = osal_task_local(task_of(h));
    configASSERT(l != NULL && index == 0);
    l->tls = value;
    l->tls_del = del;
}

void vTaskSetThreadLocalStoragePointer(TaskHandle_t h, BaseType_t index, void *value)
{
    vTaskSetThreadLocalStoragePointerAndDelCallback(h, index, value, NULL);
}

/* The end of any task, in its own context or its deleter's (osal_set_task_end_hook). */
void rtos_task_end(osal_task_t t)
{
    osal_task_local_t *l = osal_task_local(t);
    if (l != NULL && l->tls_del != NULL) {
        void (*del)(int, void *) = l->tls_del;
        l->tls_del = NULL;
        del(0, l->tls);
    }
}

/* --- Time ------------------------------------------------------------------------------------ */

TickType_t RTOS_ISR xTaskGetTickCount(void)
{
    return (TickType_t)(dsched_port_now_us() / (1000000u / configTICK_RATE_HZ));
}

TickType_t RTOS_ISR xTaskGetTickCountFromISR(void)
{
    return xTaskGetTickCount();
}

void vTaskDelay(const TickType_t ticks)
{
    if (ticks == 0u) {
        dsched_yield();
    } else {
        dsched_sleep_us(rtos_us(ticks));
    }
}

void vTaskInternalSetTimeOutState(TimeOut_t *const t)
{
    t->xOverflowCount = 0;
    t->xTimeOnEntering = xTaskGetTickCount();
}

BaseType_t xTaskCheckForTimeOut(TimeOut_t *const t, TickType_t *const left)
{
    if (*left == portMAX_DELAY) {
        return pdFALSE;
    }
    TickType_t gone = xTaskGetTickCount() - t->xTimeOnEntering;
    if (gone >= *left) {
        *left = 0;
        return pdTRUE;
    }
    *left -= gone;
    vTaskInternalSetTimeOutState(t);
    return pdFALSE;
}

/* --- Notifications --------------------------------------------------------------------------- */

static uint64_t deadline_of(TickType_t ticks)
{
    return ticks == portMAX_DELAY ? DSCHED_FOREVER : dsched_port_now_us() + rtos_us(ticks);
}

/* The calling task waits until `*word` is not zero, or its state is RECEIVED when word is NULL. The lock is held on
 * entry and on return. A task woken for any other reason looks again, so a stop or a late timeout loses nothing. */
static bool note_wait_locked(dsched_irq_t *s, osal_task_local_t *l, const uint32_t *word, TickType_t ticks)
{
    uint64_t deadline = ticks == 0u ? 0u : deadline_of(ticks);
    for (;;) {
        if (!dsched_gate_locked(s)) {
            return false;
        }
        if (word != NULL ? *word != 0u : l->note_state == NOTE_RECEIVED) {
            return true;
        }
        if (ticks == 0u || dsched_port_now_us() >= deadline) {
            return false;
        }
        l->note_state = NOTE_WAITING;
        dsched_block_locked(dsched_g.core[dsched_this_core()].cur, NULL, DSCHED_WK_NONE, deadline);
        dsched_relock(s);
    }
}

uint32_t ulTaskGenericNotifyTake(UBaseType_t index, BaseType_t clear, TickType_t ticks)
{
    configASSERT(index == 0u);
    osal_task_local_t *l = osal_task_local(dsched_current());
    dsched_irq_t s = dsched_lock();
    uint32_t value = note_wait_locked(&s, l, &l->note, ticks) ? l->note : 0u;
    if (value != 0u) {
        l->note = clear != pdFALSE ? 0u : value - 1u;
    }
    l->note_state = NOTE_NONE;
    dsched_unlock(s);
    return value;
}

BaseType_t xTaskGenericNotifyWait(UBaseType_t index, uint32_t clear_entry, uint32_t clear_exit, uint32_t *value,
                                  TickType_t ticks)
{
    configASSERT(index == 0u);
    osal_task_local_t *l = osal_task_local(dsched_current());
    dsched_irq_t s = dsched_lock();
    if (l->note_state != NOTE_RECEIVED) {
        l->note &= ~clear_entry;
    }
    bool got = note_wait_locked(&s, l, NULL, ticks);
    if (value != NULL) {
        *value = l->note;
    }
    if (got) {
        l->note &= ~clear_exit;
    }
    l->note_state = NOTE_NONE;
    dsched_unlock(s);
    return got ? pdTRUE : pdFALSE;
}

static RTOS_ISR BaseType_t notify(TaskHandle_t h, uint32_t value, eNotifyAction action, uint32_t *previous, bool *woke)
{
    dsched_task_t *t = (dsched_task_t *)h;
    osal_task_local_t *l = osal_task_local(t);
    BaseType_t r = pdPASS;
    dsched_irq_t s = dsched_lock();
    uint8_t was = l->note_state;
    if (previous != NULL) {
        *previous = l->note;
    }
    l->note_state = NOTE_RECEIVED;
    if (action == eSetBits) {
        l->note |= value;
    } else if (action == eIncrement) {
        l->note++;
    } else if (action == eSetValueWithOverwrite || (action == eSetValueWithoutOverwrite && was != NOTE_RECEIVED)) {
        l->note = value;
    } else if (action != eNoAction) {
        r = pdFAIL;
    }
    if (was == NOTE_WAITING) {
        dsched_wake_locked(t, DSCHED_WAKE_EVENT, woke);
    }
    dsched_unlock(s);
    return r;
}

BaseType_t xTaskGenericNotify(TaskHandle_t h, UBaseType_t index, uint32_t value, eNotifyAction action,
                              uint32_t *previous)
{
    configASSERT(h != NULL && index == 0u);
    return notify(h, value, action, previous, NULL);
}

BaseType_t RTOS_ISR xTaskGenericNotifyFromISR(TaskHandle_t h, UBaseType_t index, uint32_t value, eNotifyAction action,
                                              uint32_t *previous, BaseType_t *flag)
{
    (void)index;
    bool woke = false;
    if (!rtos_isr_level_ok()) {
        return pdFAIL;
    }
    BaseType_t r = notify(h, value, action, previous, &woke);
    if (flag != NULL && woke) {
        *flag = pdTRUE;
    }
    return r;
}

void RTOS_ISR vTaskGenericNotifyGiveFromISR(TaskHandle_t h, UBaseType_t index, BaseType_t *flag)
{
    (void)xTaskGenericNotifyFromISR(h, index, 0, eIncrement, NULL, flag);
}

/* --- Event lists ----------------------------------------------------------------------------- *
 * ESP-IDF's ring buffer waits on FreeRTOS's own lists, inside its critical section: the caller is marked as waiting,
 * and leaves its core when that section ends. The list's storage is FreeRTOS's; its first word, which the ring buffer
 * reads through listLIST_IS_EMPTY, says that someone may be waiting. */

typedef struct {
    volatile UBaseType_t maybe;
    dsched_waitq_t       wq;
} event_list_t;

_Static_assert(offsetof(List_t, uxNumberOfItems) == 0 && sizeof(event_list_t) <= sizeof(List_t), "List_t changed");

void vListInitialise(List_t *const list)
{
    event_list_t *e = (event_list_t *)list;
    e->maybe = 0;
    dsched_waitq_init(&e->wq);
}

void vTaskPlaceOnEventList(List_t *const list, const TickType_t ticks)
{
    event_list_t *e = (event_list_t *)list;
    dsched_irq_t s = dsched_lock();
    e->maybe = 1;
    dsched_block_locked(dsched_g.core[dsched_this_core()].cur, &e->wq, DSCHED_WK_OBJ, deadline_of(ticks));
    dsched_unlock(s);
}

BaseType_t RTOS_ISR xTaskRemoveFromEventList(const List_t *const list)
{
    event_list_t *e = (event_list_t *)(uintptr_t)list;
    bool woke = false;
    dsched_irq_t s = dsched_lock();
    dsched_task_t *t = dsched_waitq_first(&e->wq);
    if (t != NULL) {
        dsched_wake_locked(t, DSCHED_WAKE_EVENT, &woke);
    }
    e->maybe = !dsched_waitq_empty(&e->wq);
    dsched_unlock(s);
    return woke ? pdTRUE : pdFALSE;
}
