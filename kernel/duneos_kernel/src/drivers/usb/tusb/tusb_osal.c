#include "tusb_osal.h"

#include "duneos/liveness_guard.h"
#include "duneos/osal.h"

#include <errno.h>

#define TASK_NAME      "TinyUSB"
#define TASK_PRIORITY  5
#ifndef START_MS
#define START_MS       5000u
#endif
#define SEND_MS        1000u

/* --- Queue ------------------------------------------------------------------ */

void *duneos_tusb_queue_create(uint32_t depth, uint32_t item_size)
{
    return osal_queue_create(depth, item_size);
}

void duneos_tusb_queue_destroy(void *queue)
{
    osal_queue_destroy(queue);
}

bool duneos_tusb_queue_receive(void *queue, void *item, uint32_t timeout_ms)
{
    return osal_queue_receive(queue, item, timeout_ms) == 0;
}

/* The reader of a full queue may be the very task that sends: it cannot wait for ever. */
bool duneos_tusb_queue_send(void *queue, const void *item, bool in_isr)
{
    if (!in_isr) return osal_queue_send(queue, item, SEND_MS) == 0;
    bool woken = false;
    int rc = osal_queue_send_from_isr(queue, item, &woken);
    osal_yield_from_isr(woken);
    return rc == 0;
}

bool duneos_tusb_queue_empty(void *queue)
{
    return osal_queue_count(queue) == 0;
}

/* --- Locks ------------------------------------------------------------------- */

void *duneos_tusb_mutex_create(void)
{
    return osal_mutex_create();
}

void duneos_tusb_mutex_destroy(void *mutex)
{
    osal_mutex_destroy(mutex);
}

bool duneos_tusb_mutex_lock(void *mutex, uint32_t timeout_ms)
{
    if (timeout_ms != DUNEOS_TUSB_FOREVER) return osal_mutex_lock_timeout(mutex, timeout_ms) == 0;
    if (osal_mutex_trylock(mutex) == 0) return true;
    int section = duneos_liveness_guard_enter("usb/lock", DUNEOS_LIVENESS_USB_LOCK_MS);
    int rc = osal_mutex_lock(mutex);
    duneos_liveness_guard_leave(section);
    return rc == 0;
}

bool duneos_tusb_mutex_unlock(void *mutex)
{
    return osal_mutex_unlock(mutex) == 0;
}

static osal_spinlock_t s_spin = OSAL_SPINLOCK_INIT;

void duneos_tusb_spin_lock(bool in_isr)
{
    if (in_isr) osal_critical_enter_isr(&s_spin);
    else osal_critical_enter(&s_spin);
}

void duneos_tusb_spin_unlock(bool in_isr)
{
    if (in_isr) osal_critical_exit_isr(&s_spin);
    else osal_critical_exit(&s_spin);
}

void duneos_tusb_delay_ms(uint32_t ms)
{
    osal_delay_ms(ms);
}

/* --- The device task ----------------------------------------------------------- */

static struct {
    bool (*init)(void);
    void (*serve)(void);
    osal_sem_t    done;
    volatile bool ok;
} s_task;

static void device_task(void *arg)
{
    (void)arg;
    s_task.ok = s_task.init();
    bool ok = s_task.ok;
    osal_sem_give(s_task.done);
    while (ok) s_task.serve();
    osal_task_delete(NULL);
}

int duneos_tusb_task_start(uint32_t stack_size, bool (*init)(void), void (*serve)(void))
{
    osal_task_t task = NULL;
    osal_task_config_t cfg = {
        .name = TASK_NAME, .func = device_task, .stack_size = stack_size,
        .priority = TASK_PRIORITY, .core_id = OSAL_NUM_CORES > 1 ? 1 : 0,
    };
    s_task.init = init;
    s_task.serve = serve;
    s_task.done = osal_sem_create_binary();
    if (!s_task.done) return -ENOMEM;

    int rc = osal_task_create(&cfg, &task);
    if (rc == 0 && osal_sem_take(s_task.done, START_MS) != 0) {
        /* Still inside init: it waits on a controller that does not answer. */
        osal_task_delete(task);
        rc = -ETIMEDOUT;
    }
    if (rc == 0 && !s_task.ok) rc = -EIO;
    osal_sem_destroy(s_task.done);
    s_task.done = NULL;
    return rc;
}

int duneos_tusb_timer_start(const char *name, uint32_t ms, bool periodic, void (*cb)(void *arg))
{
    osal_utimer_t t = osal_utimer_create(name, cb, NULL);
    if (!t) return -ENOMEM;
    return periodic ? osal_utimer_start_periodic(t, ms * 1000u)
                    : osal_utimer_start_once(t, (uint64_t)ms * 1000u);
}

/* --- Memory --------------------------------------------------------------------- */

void *duneos_tusb_alloc(size_t size)
{
    return osal_mem_alloc(size, OSAL_MEM_INTERNAL);
}

void *duneos_tusb_dma_alloc(size_t align, size_t size)
{
    return osal_mem_aligned_alloc(align, size, OSAL_MEM_DMA);
}

void duneos_tusb_free(void *ptr)
{
    osal_mem_free(ptr);
}
