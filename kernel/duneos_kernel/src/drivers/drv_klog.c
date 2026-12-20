#include "duneos/dev_driver.h"
#include "duneos/driver_init.h"
#include "duneos/hal_time.h"
#include "duneos/klog.h"
#include "duneos/osal.h"
#include <stddef.h>

/* Per-fd position in the klog ring buffer (absolute byte offset). */
typedef struct {
    size_t pos;
} klog_priv_t;

_Static_assert(sizeof(klog_priv_t) <= DUNEOS_DEV_PRIV_SIZE, "klog_priv_t too large");

static int klog_open(duneos_devfd_t *fd, int flags)
{
    (void)flags;
    klog_priv_t *p = (klog_priv_t *)fd->priv;
    p->pos = klog_ring_oldest();
    return 0;
}

static ssize_t klog_read(duneos_devfd_t *fd, void *buf, size_t len)
{
    klog_priv_t *p = (klog_priv_t *)fd->priv;
    return (ssize_t)klog_ring_read(&p->pos, buf, len);
}

#define RATE_TASKS 8

typedef struct {
    const void *task;
    klog_rate_t rate;
} rate_slot_t;

static rate_slot_t     s_rate[RATE_TASKS];
static unsigned        s_rate_next;
static osal_spinlock_t s_rate_mux = OSAL_SPINLOCK_INIT;

/* The budget is per task, not per fd: an app cannot widen it by opening the node again. */
static bool rate_admit(const void *task, uint32_t now_ms, uint32_t *dropped)
{
    osal_critical_enter(&s_rate_mux);
    rate_slot_t *slot = NULL;
    for (unsigned i = 0; i < RATE_TASKS; i++) {
        if (s_rate[i].task == task) {
            slot = &s_rate[i];
            break;
        }
    }
    if (!slot) {
        slot = &s_rate[s_rate_next++ % RATE_TASKS];
        slot->task = task;
        slot->rate = (klog_rate_t){0};
    }
    bool ok = klog_rate_admit(&slot->rate, now_ms, dropped);
    osal_critical_exit(&s_rate_mux);
    return ok;
}

/* A write is one record, prefixed with the writing app's name. The whole length is
 * reported as consumed, truncated or dropped, so a writer never retries. */
static ssize_t klog_write_dev(duneos_devfd_t *fd, const void *buf, size_t len)
{
    (void)fd;
    if (!buf) return -1;
    osal_task_t self = osal_task_current();
    const char *tag  = osal_task_name(self);
    if (!tag || !tag[0]) tag = "app";

    char text[KLOG_REC_TEXT_MAX + 1];
    char level;
    size_t n = klog_record_parse((const char *)buf, len, &level, text, sizeof(text));
    if (n == 0) return (ssize_t)len;

    uint32_t dropped;
    if (!rate_admit(self, (uint32_t)(duneos_hal_monotonic_us() / 1000u), &dropped)) {
        return (ssize_t)len;
    }
    if (dropped) klog_w(tag, "%u records dropped (rate limit)", (unsigned)dropped);
    switch (level) {
    case 'E': klog_e(tag, "%s", text); break;
    case 'W': klog_w(tag, "%s", text); break;
    case 'D': klog_d(tag, "%s", text); break;
    default:  klog_i(tag, "%s", text); break;
    }
    return (ssize_t)len;
}

static const duneos_dev_driver_t s_drv_klog = {
    .name  = "klog",
    .open  = klog_open,
    .read  = klog_read,
    .write = klog_write_dev,
};

void drv_klog_register(void)
{
    duneos_dev_register(&s_drv_klog);
}

DUNEOS_DRIVER_REGISTER(5, drv_klog_register);
