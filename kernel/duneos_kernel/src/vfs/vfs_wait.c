#include "duneos/vfs_wait.h"

#include <errno.h>
#include <string.h>

/* osal_uptime_ms truncates, so a deadline taken from it can be nearly a
 * millisecond early in real time; one extra millisecond keeps "never early". */
#define DEADLINE_SLACK_MS 1u

static bool set_empty(const duneos_vfs_wait_set_t *s)
{
    for (int k = 0; k < DUNEOS_VFS_WAIT_KINDS; k++)
        if (s->mask[k]) return false;
    return true;
}

/* Waiter table lock held. Records the bits `w` watches among `bits` (one per
 * fd) for `kinds` and returns whether any matched. */
static bool record(duneos_vfs_waiter_t *w, uint64_t bits, uint32_t kinds)
{
    bool hit = false;
    for (int k = 0; k < DUNEOS_VFS_WAIT_KINDS; k++) {
        if (!(kinds & (1u << k))) continue;
        uint64_t m = w->watch.mask[k] & bits;
        if (m) {
            w->ready.mask[k] |= m;
            hit = true;
        }
    }
    return hit;
}

static void drain(osal_sem_t sem)
{
    while (osal_sem_take(sem, 0) == 0) {
    }
}

int duneos_vfs_wait_init(duneos_vfs_waitq_t *q)
{
    memset(q, 0, sizeof(*q));
    q->lock = (osal_spinlock_t)OSAL_SPINLOCK_INIT;
    for (int i = 0; i < DUNEOS_VFS_WAIT_MAX; i++) {
        q->w[i].sem = osal_sem_create_binary();
        if (!q->w[i].sem) {
            duneos_vfs_wait_deinit(q);
            return -ENOMEM;
        }
    }
    return 0;
}

void duneos_vfs_wait_deinit(duneos_vfs_waitq_t *q)
{
    for (int i = 0; i < DUNEOS_VFS_WAIT_MAX; i++) {
        if (q->w[i].sem) osal_sem_destroy(q->w[i].sem);
        q->w[i].sem = NULL;
        q->w[i].active = false;
    }
}

int duneos_vfs_wait_begin(duneos_vfs_waitq_t *q, const void *owner,
                          const duneos_vfs_wait_set_t *watch)
{
    int idx = -ENOMEM;

    osal_critical_enter(&q->lock);
    for (int i = 0; i < DUNEOS_VFS_WAIT_MAX; i++) {
        if (q->w[i].active) continue;
        q->w[i].active = true;
        q->w[i].stop   = false;
        q->w[i].owner  = owner;
        q->w[i].watch  = *watch;
        memset(&q->w[i].ready, 0, sizeof(q->w[i].ready));
        idx = i;
        break;
    }
    osal_critical_exit(&q->lock);

    /* Claimed first, drained after: a token left by the slot's previous wait
     * must not satisfy this one, and a notify landing in between is already
     * in `ready`, which block checks before it sleeps. */
    if (idx >= 0) drain(q->w[idx].sem);
    return idx;
}

int duneos_vfs_wait_block(duneos_vfs_waitq_t *q, int idx, uint32_t timeout_ms,
                          duneos_vfs_wait_set_t *ready)
{
    if (idx < 0 || idx >= DUNEOS_VFS_WAIT_MAX) return -EINVAL;
    duneos_vfs_waiter_t *w = &q->w[idx];

    bool forever = timeout_ms == OSAL_WAIT_FOREVER;
    uint32_t start = osal_uptime_ms();
    uint32_t span  = timeout_ms < OSAL_WAIT_FOREVER - DEADLINE_SLACK_MS
                         ? timeout_ms + DEADLINE_SLACK_MS : timeout_ms;

    for (;;) {
        bool stopped, got;
        osal_critical_enter(&q->lock);
        stopped = w->stop;
        got = !set_empty(&w->ready);
        if (got) *ready = w->ready;
        osal_critical_exit(&q->lock);

        if (stopped) return -EINTR;
        if (got) return 1;
        if (timeout_ms == 0) return 0;

        uint32_t wait_ms = OSAL_WAIT_FOREVER;
        if (!forever) {
            uint32_t elapsed = osal_uptime_ms() - start;
            if (elapsed >= span) return 0;
            wait_ms = span - elapsed;
        }
        (void)osal_sem_take(w->sem, wait_ms);
    }
}

void duneos_vfs_wait_end(duneos_vfs_waitq_t *q, int idx)
{
    if (idx < 0 || idx >= DUNEOS_VFS_WAIT_MAX) return;
    osal_critical_enter(&q->lock);
    q->w[idx].active = false;
    q->w[idx].owner  = NULL;
    osal_critical_exit(&q->lock);
}

void duneos_vfs_wait_rearm(duneos_vfs_waitq_t *q, int idx)
{
    if (idx < 0 || idx >= DUNEOS_VFS_WAIT_MAX) return;
    osal_critical_enter(&q->lock);
    memset(&q->w[idx].ready, 0, sizeof(q->w[idx].ready));
    osal_critical_exit(&q->lock);
}

int duneos_vfs_wait_notify_mask(duneos_vfs_waitq_t *q, uint64_t fds, uint32_t kinds)
{
    if (!fds) return 0;

    uint32_t wake = 0;
    int n = 0;
    osal_critical_enter(&q->lock);
    for (int i = 0; i < DUNEOS_VFS_WAIT_MAX; i++) {
        if (q->w[i].active && record(&q->w[i], fds, kinds)) {
            wake |= 1u << i;
            n++;
        }
    }
    osal_critical_exit(&q->lock);

    /* Given after the lock is dropped: a give can reschedule. */
    for (int i = 0; i < DUNEOS_VFS_WAIT_MAX; i++)
        if (wake & (1u << i)) (void)osal_sem_give(q->w[i].sem);
    return n;
}

int duneos_vfs_wait_notify_mask_isr(duneos_vfs_waitq_t *q, uint64_t fds, uint32_t kinds,
                                    bool *higher_prio_task_woken)
{
    if (!fds) return 0;

    uint32_t wake = 0;
    int n = 0;
    osal_critical_enter_isr(&q->lock);
    for (int i = 0; i < DUNEOS_VFS_WAIT_MAX; i++) {
        if (q->w[i].active && record(&q->w[i], fds, kinds)) {
            wake |= 1u << i;
            n++;
        }
    }
    osal_critical_exit_isr(&q->lock);

    for (int i = 0; i < DUNEOS_VFS_WAIT_MAX; i++) {
        if (!(wake & (1u << i))) continue;
        bool woken = false;
        (void)osal_sem_give_from_isr(q->w[i].sem, &woken);
        if (woken && higher_prio_task_woken) *higher_prio_task_woken = true;
    }
    return n;
}

int duneos_vfs_wait_notify(duneos_vfs_waitq_t *q, int fd, uint32_t kinds)
{
    if (fd < 0 || fd >= DUNEOS_VFS_FD_MAX) return 0;
    return duneos_vfs_wait_notify_mask(q, (uint64_t)1 << fd, kinds);
}

int duneos_vfs_wait_notify_isr(duneos_vfs_waitq_t *q, int fd, uint32_t kinds,
                               bool *higher_prio_task_woken)
{
    if (fd < 0 || fd >= DUNEOS_VFS_FD_MAX) return 0;
    return duneos_vfs_wait_notify_mask_isr(q, (uint64_t)1 << fd, kinds,
                                           higher_prio_task_woken);
}

int duneos_vfs_wait_wake_task(duneos_vfs_waitq_t *q, const void *owner)
{
    uint32_t wake = 0;
    int n = 0;
    osal_critical_enter(&q->lock);
    for (int i = 0; i < DUNEOS_VFS_WAIT_MAX; i++) {
        if (q->w[i].active && q->w[i].owner == owner) {
            q->w[i].stop = true;
            wake |= 1u << i;
            n++;
        }
    }
    osal_critical_exit(&q->lock);

    for (int i = 0; i < DUNEOS_VFS_WAIT_MAX; i++)
        if (wake & (1u << i)) (void)osal_sem_give(q->w[i].sem);
    return n;
}

int duneos_vfs_wait_reap(duneos_vfs_waitq_t *q, const void *owner)
{
    int n = 0;
    osal_critical_enter(&q->lock);
    for (int i = 0; i < DUNEOS_VFS_WAIT_MAX; i++) {
        if (q->w[i].active && q->w[i].owner == owner) {
            q->w[i].active = false;
            q->w[i].owner  = NULL;
            n++;
        }
    }
    osal_critical_exit(&q->lock);
    return n;
}

int duneos_vfs_wait_active(duneos_vfs_waitq_t *q)
{
    int n = 0;
    osal_critical_enter(&q->lock);
    for (int i = 0; i < DUNEOS_VFS_WAIT_MAX; i++)
        if (q->w[i].active) n++;
    osal_critical_exit(&q->lock);
    return n;
}
