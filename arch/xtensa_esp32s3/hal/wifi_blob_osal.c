#include "wifi_blob.h"

#include <string.h>

#include "duneos/klog.h"
#include "duneos/osal.h"

#ifndef IRAM_ATTR
#include "esp_attr.h"
#endif

static const char *TAG = "duneos/wifi_blob";

/* --- From the WiFi interrupt ------------------------------------------------ */

uint32_t IRAM_ATTR wb_int_disable(void *lock)
{
    osal_critical_enter_safe(lock);
    return 0;
}

void IRAM_ATTR wb_int_restore(void *lock, uint32_t state)
{
    (void)state;
    osal_critical_exit_safe(lock);
}

void IRAM_ATTR wb_yield_from_isr(void)
{
    osal_yield_from_isr(true);
}

int32_t IRAM_ATTR wb_queue_send_from_isr(void *queue, void *item, void *woken)
{
    bool switch_now = false;
    int rc = osal_queue_send_from_isr(queue, item, &switch_now);
    if (switch_now && woken) *(int32_t *)woken = 1;
    return rc == 0;
}

/* --- Locks ------------------------------------------------------------------ */

void *wb_lock_create(void)
{
    osal_spinlock_t *lock = osal_mem_alloc(sizeof(*lock), OSAL_MEM_INTERNAL);
    if (lock) *lock = (osal_spinlock_t)OSAL_SPINLOCK_INIT;
    return lock;
}

void *wb_sem_create(uint32_t max, uint32_t init)
{
    return osal_sem_create_counting(max, init);
}

void wb_sem_delete(void *sem)
{
    osal_sem_destroy(sem);
}

int32_t wb_sem_take(void *sem, uint32_t ticks)
{
    return osal_sem_take(sem, osal_ticks_to_ms(ticks)) == 0;
}

int32_t wb_sem_give(void *sem)
{
    return osal_sem_give(sem) == 0;
}

void *wb_mutex_create(void)
{
    return osal_rmutex_create();
}

void wb_mutex_delete(void *mutex)
{
    osal_rmutex_destroy(mutex);
}

int32_t wb_mutex_lock(void *mutex)
{
    return osal_rmutex_lock(mutex, OSAL_WAIT_FOREVER) == 0;
}

int32_t wb_mutex_unlock(void *mutex)
{
    return osal_rmutex_unlock(mutex) == 0;
}

/* --- Queues and event groups ------------------------------------------------ */

typedef struct {
    osal_queue_t handle;
    void        *storage;
} wifi_queue_t;

void *wb_queue_create(uint32_t length, uint32_t item_size)
{
    return osal_queue_create(length, item_size);
}

int32_t wb_queue_send(void *queue, void *item, uint32_t ticks)
{
    return osal_queue_send(queue, item, osal_ticks_to_ms(ticks)) == 0;
}

int32_t wb_queue_send_front(void *queue, void *item, uint32_t ticks)
{
    return osal_queue_send_front(queue, item, osal_ticks_to_ms(ticks)) == 0;
}

int32_t wb_queue_recv(void *queue, void *item, uint32_t ticks)
{
    return osal_queue_receive(queue, item, osal_ticks_to_ms(ticks)) == 0;
}

void *wb_wifi_queue_create(int length, int item_size)
{
    if (length <= 0 || item_size <= 0) return NULL;
    wifi_queue_t *q = osal_mem_calloc(1, sizeof(*q), OSAL_MEM_INTERNAL);
    if (!q) return NULL;
    q->handle = osal_queue_create((uint32_t)length, (uint32_t)item_size);
    if (!q->handle) {
        osal_mem_free(q);
        return NULL;
    }
    return q;
}

void wb_wifi_queue_delete(void *wifi_queue)
{
    wifi_queue_t *q = wifi_queue;
    if (!q) return;
    osal_queue_destroy(q->handle);
    osal_mem_free(q);
}

uint32_t wb_evgrp_set(void *group, uint32_t bits)
{
    uint32_t now = 0;
    if (osal_evgrp_set(group, bits) == 0) osal_evgrp_get(group, &now);
    return now;
}

uint32_t wb_evgrp_clear(void *group, uint32_t bits)
{
    uint32_t before = 0;
    osal_evgrp_get(group, &before);
    osal_evgrp_clear(group, bits);
    return before;
}

uint32_t wb_evgrp_wait(void *group, uint32_t bits, int clear, int all, uint32_t ticks)
{
    uint32_t got = 0;
    osal_evgrp_wait(group, bits, clear != 0, all != 0, osal_ticks_to_ms(ticks), &got);
    return got;
}

/* --- Tasks ------------------------------------------------------------------ */

int32_t wb_task_create_on(void *func, const char *name, uint32_t stack, void *arg, uint32_t prio,
                          void *out_handle, uint32_t core)
{
    const osal_task_config_t cfg = {
        .name       = name,
        .func       = (osal_task_func_t)func,
        .arg        = arg,
        .stack_size = stack,
        .priority   = (uint8_t)prio,
        .core_id    = core < OSAL_NUM_CORES ? (int)core : OSAL_CORE_ANY,
    };
    return osal_task_create(&cfg, out_handle) == 0;
}

int32_t wb_task_create(void *func, const char *name, uint32_t stack, void *arg, uint32_t prio,
                       void *out_handle)
{
    return wb_task_create_on(func, name, stack, arg, prio, out_handle, UINT32_MAX);
}

void wb_task_delay(uint32_t ticks)
{
    osal_delay_ms(osal_ticks_to_ms(ticks));
}

void *wb_task_current(void)
{
    return osal_task_current();
}

int32_t wb_ms_to_ticks(uint32_t ms)
{
    return (int32_t)osal_ms_to_ticks(ms);
}

int32_t wb_priorities(void)
{
    return (int32_t)osal_max_priority() + 1;
}

/* --- Timers ----------------------------------------------------------------- */

#define TIMER_SET 0x12121212u

static osal_utimer_t timer_of(const wb_timer_t *t)
{
    return t->expire == TIMER_SET ? t->arg : NULL;
}

/* A timer that is still set keeps its first function, as with ESP-IDF's: the blob ends one with done. */
void wb_timer_setfn(void *timer, void *func, void *arg)
{
    wb_timer_t *t = timer;
    if (timer_of(t)) return;
    memset(t, 0, sizeof(*t));
    t->arg = osal_utimer_create("wifi", (osal_timer_cb_t)func, arg);
    if (t->arg) t->expire = TIMER_SET;
    else klog_e(TAG, "timer: out of memory");
}

static void arm(void *timer, uint64_t us, bool repeat)
{
    osal_utimer_t u = timer_of(timer);
    if (repeat) osal_utimer_start_periodic(u, us > UINT32_MAX ? UINT32_MAX : (uint32_t)us);
    else osal_utimer_start_once(u, us);
}

void wb_timer_arm(void *timer, uint32_t ms, bool repeat)
{
    arm(timer, (uint64_t)ms * 1000u, repeat);
}

void wb_timer_arm_us(void *timer, uint32_t us, bool repeat)
{
    arm(timer, us, repeat);
}

void wb_timer_disarm(void *timer)
{
    osal_utimer_stop(timer_of(timer));
}

void wb_timer_done(void *timer)
{
    wb_timer_t *t = timer;
    osal_utimer_t u = timer_of(t);
    if (!u) return;
    t->expire = 0;
    t->arg    = NULL;
    osal_utimer_destroy(u);
}

/* --- Memory ----------------------------------------------------------------- */

void *wb_malloc(size_t size)
{
    void *p = osal_mem_alloc(size, OSAL_MEM_INTERNAL);
    return p ? p : osal_mem_alloc(size, OSAL_MEM_ANY);
}

void *wb_realloc(void *ptr, size_t size)
{
    return osal_mem_realloc(ptr, size, OSAL_MEM_ANY);
}

void *wb_calloc(size_t n, size_t size)
{
    void *p = osal_mem_calloc(n, size, OSAL_MEM_INTERNAL);
    return p ? p : osal_mem_calloc(n, size, OSAL_MEM_ANY);
}

void *wb_zalloc(size_t size)
{
    return wb_calloc(1, size);
}

void *wb_dma_malloc(size_t size)
{
    return osal_mem_alloc(size, OSAL_MEM_DMA);
}

void *wb_dma_realloc(void *ptr, size_t size)
{
    return osal_mem_realloc(ptr, size, OSAL_MEM_DMA);
}

void *wb_dma_calloc(size_t n, size_t size)
{
    return osal_mem_calloc(n, size, OSAL_MEM_DMA);
}

void *wb_dma_zalloc(size_t size)
{
    return osal_mem_calloc(1, size, OSAL_MEM_DMA);
}

uint32_t wb_free_internal(void)
{
    osal_mem_info_t info;
    osal_mem_info(OSAL_MEM_INTERNAL, &info);
    return (uint32_t)info.total_free;
}
