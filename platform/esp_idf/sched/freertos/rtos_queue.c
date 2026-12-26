/* FreeRTOS's queues, semaphores and mutexes over dsched. One handle type, as in FreeRTOS: the same calls serve all. */
#include "rtos_internal.h"

enum { KIND_QUEUE, KIND_SEM, KIND_MUTEX };

struct QueueDefinition {
    union {
        dsched_queue_t q;
        dsched_sem_t   s;
        dsched_mutex_t m;
    } u;
    uint8_t kind;
    uint8_t owned;       /* allocated here: freed by the delete */
};
typedef struct QueueDefinition obj_t;

_Static_assert(sizeof(obj_t) <= sizeof(StaticQueue_t), "an object no longer fits the caller's static storage");

static obj_t *sem_init(obj_t *o, bool owned, uint32_t max, uint32_t initial)
{
    if (o != NULL) {
        o->kind = KIND_SEM;
        o->owned = owned;
        dsched_sem_init(&o->u.s, max, initial);
    }
    return o;
}

static obj_t *mutex_init(obj_t *o, bool owned, uint8_t type)
{
    if (o != NULL) {
        o->kind = KIND_MUTEX;
        o->owned = owned;
        dsched_mutex_init(&o->u.m, type == queueQUEUE_TYPE_RECURSIVE_MUTEX);
    }
    return o;
}

/* An item of no size carries nothing but its arrival: a semaphore. */
static obj_t *queue_init(obj_t *o, bool owned, uint8_t *buf, uint32_t length, uint32_t item_size)
{
    if (o == NULL || length == 0u) {
        return NULL;
    }
    if (item_size == 0u) {
        return sem_init(o, owned, length, 0);
    }
    o->kind = KIND_QUEUE;
    o->owned = owned;
    return dsched_queue_init(&o->u.q, buf, item_size, length) == 0 ? o : NULL;
}

/* --- Creation and end ------------------------------------------------------------------------ */

QueueHandle_t xQueueGenericCreate(const UBaseType_t length, const UBaseType_t item_size, const uint8_t type)
{
    (void)type;
    obj_t *o = pvPortMalloc(sizeof *o + (size_t)length * item_size);
    obj_t *r = queue_init(o, true, (uint8_t *)(o + 1), length, item_size);
    if (r == NULL) {
        vPortFree(o);
    }
    return r;
}

QueueHandle_t xQueueGenericCreateStatic(const UBaseType_t length, const UBaseType_t item_size, uint8_t *storage,
                                        StaticQueue_t *obj, const uint8_t type)
{
    (void)type;
    return queue_init((obj_t *)obj, false, storage, length, item_size);
}

QueueHandle_t xQueueCreateCountingSemaphore(const UBaseType_t max, const UBaseType_t initial)
{
    return sem_init(pvPortMalloc(sizeof(obj_t)), true, max, initial);
}

QueueHandle_t xQueueCreateCountingSemaphoreStatic(const UBaseType_t max, const UBaseType_t initial, StaticQueue_t *obj)
{
    return sem_init((obj_t *)obj, false, max, initial);
}

QueueHandle_t xQueueCreateMutex(const uint8_t type)
{
    return mutex_init(pvPortMalloc(sizeof(obj_t)), true, type);
}

QueueHandle_t xQueueCreateMutexStatic(const uint8_t type, StaticQueue_t *obj)
{
    return mutex_init((obj_t *)obj, false, type);
}

void vQueueDelete(QueueHandle_t h)
{
    obj_t *o = h;
    configASSERT(o);
    switch (o->kind) {
    case KIND_QUEUE: dsched_queue_deinit(&o->u.q); break;
    case KIND_SEM:   dsched_sem_deinit(&o->u.s);   break;
    default:         dsched_mutex_deinit(&o->u.m); break;
    }
    if (o->owned) {
        vPortFree(o);
    }
}

/* --- Mutexes --------------------------------------------------------------------------------- */

static bool mutex_take(obj_t *o, uint64_t us)
{
    if (rtos_before_tasks()) {
        return true;
    }
    int r = dsched_mutex_lock(&o->u.m, us);
    /* A task that waits for a mutex it holds waits its whole time in FreeRTOS, for ever if it said so. */
    if (r == -DSCHED_EDEADLK && us != 0u) {
        us == DSCHED_FOREVER ? (void)dsched_task_suspend(NULL) : dsched_sleep_us(us);
    }
    return r == 0;
}

static RTOS_ISR bool mutex_give(obj_t *o)
{
    return rtos_before_tasks() || dsched_mutex_unlock(&o->u.m) == 0;
}

BaseType_t xQueueTakeMutexRecursive(QueueHandle_t h, TickType_t ticks)
{
    configASSERT(h);
    return mutex_take(h, rtos_us(ticks)) ? pdPASS : pdFAIL;
}

BaseType_t xQueueGiveMutexRecursive(QueueHandle_t h)
{
    configASSERT(h);
    return mutex_give(h) ? pdPASS : pdFAIL;
}

TaskHandle_t xQueueGetMutexHolder(QueueHandle_t h)
{
    obj_t *o = h;
    return o->kind == KIND_MUTEX ? (TaskHandle_t)__atomic_load_n(&o->u.m.owner, __ATOMIC_RELAXED) : NULL;
}

/* --- Send and give --------------------------------------------------------------------------- */

BaseType_t xQueueGenericSend(QueueHandle_t h, const void *item, TickType_t ticks, const BaseType_t pos)
{
    obj_t *o = h;
    configASSERT(o);
    if (o->kind == KIND_SEM) {
        return dsched_sem_give(&o->u.s, NULL) == 0 ? pdPASS : errQUEUE_FULL;
    }
    if (o->kind == KIND_MUTEX) {
        bool given = mutex_give(o);
        configASSERT(given);
        return given ? pdPASS : errQUEUE_FULL;
    }
    configASSERT(pos != queueOVERWRITE);
    return dsched_queue_send(&o->u.q, item, pos == queueSEND_TO_FRONT, rtos_us(ticks), NULL) == 0 ? pdPASS
                                                                                                  : errQUEUE_FULL;
}

static RTOS_ISR void woken(BaseType_t *flag, bool woke)
{
    if (flag != NULL && woke) {
        *flag = pdTRUE;
    }
}

BaseType_t RTOS_ISR xQueueGenericSendFromISR(QueueHandle_t h, const void *const item, BaseType_t *const flag,
                                             const BaseType_t pos)
{
    obj_t *o = h;
    bool woke = false;
    if (!rtos_isr_level_ok()) {
        return errQUEUE_FULL;
    }
    int r = o->kind == KIND_SEM ? dsched_sem_give(&o->u.s, &woke)
                                : dsched_queue_send(&o->u.q, item, pos == queueSEND_TO_FRONT, 0, &woke);
    woken(flag, woke);
    return r == 0 ? pdTRUE : errQUEUE_FULL;
}

BaseType_t RTOS_ISR xQueueGiveFromISR(QueueHandle_t h, BaseType_t *const flag)
{
    obj_t *o = h;
    bool woke = false;
    if (!rtos_isr_level_ok()) {
        return errQUEUE_FULL;
    }
    if (o->kind == KIND_MUTEX) {
        return mutex_give(o) ? pdTRUE : errQUEUE_FULL;
    }
    int r = dsched_sem_give(&o->u.s, &woke);
    woken(flag, woke);
    return r == 0 ? pdTRUE : errQUEUE_FULL;
}

/* --- Receive and take ------------------------------------------------------------------------ */

BaseType_t xQueueReceive(QueueHandle_t h, void *const item, TickType_t ticks)
{
    obj_t *o = h;
    configASSERT(o);
    int r = o->kind == KIND_SEM ? dsched_sem_take(&o->u.s, rtos_us(ticks))
                                : dsched_queue_receive(&o->u.q, item, rtos_us(ticks));
    return r == 0 ? pdPASS : errQUEUE_EMPTY;
}

BaseType_t xQueueSemaphoreTake(QueueHandle_t h, TickType_t ticks)
{
    obj_t *o = h;
    configASSERT(o);
    if (o->kind == KIND_MUTEX) {
        return mutex_take(o, rtos_us(ticks)) ? pdPASS : errQUEUE_EMPTY;
    }
    return dsched_sem_take(&o->u.s, rtos_us(ticks)) == 0 ? pdPASS : errQUEUE_EMPTY;
}

/* A mutex taken in an interrupt (the C library's locks) is held by the interrupted task until the same interrupt gives
 * it back. */
BaseType_t RTOS_ISR xQueueReceiveFromISR(QueueHandle_t h, void *const item, BaseType_t *const flag)
{
    obj_t *o = h;
    (void)flag;      /* a task that waits for room asks for its switch itself */
    if (!rtos_isr_level_ok()) {
        return pdFAIL;
    }
    int r;
    switch (o->kind) {
    case KIND_QUEUE: r = dsched_queue_receive(&o->u.q, item, 0); break;
    case KIND_SEM:   r = dsched_sem_take(&o->u.s, 0); break;
    default:         r = rtos_before_tasks() ? 0 : dsched_mutex_lock(&o->u.m, 0); break;
    }
    return r == 0 ? pdPASS : pdFAIL;
}

/* --- State ----------------------------------------------------------------------------------- */

static RTOS_ISR UBaseType_t waiting(const obj_t *o)
{
    switch (o->kind) {
    case KIND_QUEUE: return __atomic_load_n(&o->u.q.count, __ATOMIC_RELAXED);
    case KIND_SEM:   return __atomic_load_n(&o->u.s.count, __ATOMIC_RELAXED);
    default:         return __atomic_load_n(&o->u.m.depth, __ATOMIC_RELAXED) == 0u;
    }
}

UBaseType_t uxQueueMessagesWaiting(const QueueHandle_t h)
{
    return waiting(h);
}

UBaseType_t uxQueueSpacesAvailable(const QueueHandle_t h)
{
    const obj_t *o = h;
    return (o->kind == KIND_QUEUE ? o->u.q.length : o->u.s.max) - waiting(o);
}

BaseType_t RTOS_ISR xQueueIsQueueFullFromISR(const QueueHandle_t h)
{
    const obj_t *o = h;
    return waiting(o) >= (o->kind == KIND_QUEUE ? o->u.q.length : o->u.s.max) ? pdTRUE : pdFALSE;
}

BaseType_t xQueueGenericReset(QueueHandle_t h, BaseType_t fresh)
{
    obj_t *o = h;
    (void)fresh;
    uint32_t item[DSCHED_QUEUE_ITEM_MAX / sizeof(uint32_t)];
    while (xQueueReceive(o, item, 0) == pdPASS) {
    }
    return pdPASS;
}

/* --- ESP-IDF's additions: storage of a chosen kind of memory --------------------------------- */

#ifdef ESP_PLATFORM
#include "esp_heap_caps.h"

QueueHandle_t xQueueCreateWithCaps(UBaseType_t length, UBaseType_t item_size, UBaseType_t caps)
{
    obj_t *o = heap_caps_malloc(sizeof *o + (size_t)length * item_size, caps);
    obj_t *r = queue_init(o, true, (uint8_t *)(o + 1), length, item_size);
    if (r == NULL) {
        heap_caps_free(o);
    }
    return r;
}

void vQueueDeleteWithCaps(QueueHandle_t h)
{
    vQueueDelete(h);
}

SemaphoreHandle_t xSemaphoreCreateGenericWithCaps(UBaseType_t max, UBaseType_t initial, const uint8_t type,
                                                  UBaseType_t caps)
{
    obj_t *o = heap_caps_malloc(sizeof *o, caps);
    switch (type) {
    case queueQUEUE_TYPE_MUTEX:
    case queueQUEUE_TYPE_RECURSIVE_MUTEX:  return mutex_init(o, true, type);
    case queueQUEUE_TYPE_BINARY_SEMAPHORE: return sem_init(o, true, 1, 0);
    default:                               return sem_init(o, true, max, initial);
    }
}

void vSemaphoreDeleteWithCaps(SemaphoreHandle_t h)
{
    vQueueDelete(h);
}
#endif
