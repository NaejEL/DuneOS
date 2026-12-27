/*
 * lwIP's operating system layer (lwIP's doc/sys_arch.txt) over duneos/osal.h: semaphores, mutexes,
 * mailboxes, the TCP/IP thread and time. A timeout of 0 waits for ever.
 */

#include "lwip/opt.h"
#include "lwip/err.h"
#include "lwip/sys.h"
#include "lwip/priv/api_msg.h"

#include "duneos/osal.h"

_Static_assert(SYS_MBOX_EMPTY == SYS_ARCH_TIMEOUT, "both waits report an empty mailbox the same way");

static uint32_t wait_ms(u32_t timeout)
{
    return timeout == 0 ? OSAL_WAIT_FOREVER : timeout;
}

/* --- semaphores ------------------------------------------------------------------------- */

err_t sys_sem_new(sys_sem_t *sem, u8_t count)
{
    if (osal_sem_create_binary_static(sem) == NULL) return ERR_MEM;
    if (count) (void)osal_sem_give(sem);
    return ERR_OK;
}

void sys_sem_signal(sys_sem_t *sem)
{
    (void)osal_sem_give(sem);       /* given already: a signal, not a count */
}

u32_t sys_arch_sem_wait(sys_sem_t *sem, u32_t timeout)
{
    return osal_sem_take(sem, wait_ms(timeout)) == 0 ? 0 : SYS_ARCH_TIMEOUT;
}

void sys_sem_free(sys_sem_t *sem)
{
    sys_sem_set_invalid(sem);       /* the storage is the caller's */
}

/* One per task, on first use; the OSAL frees it with the task. */
sys_sem_t *sys_thread_sem_get(void)
{
    return (sys_sem_t *)osal_task_sem();
}

sys_sem_t *sys_thread_sem_init(void)
{
    return sys_thread_sem_get();
}

void sys_thread_sem_deinit(void)
{
}

/* --- mutexes ---------------------------------------------------------------------------- */

err_t sys_mutex_new(sys_mutex_t *mutex)
{
    *mutex = osal_mutex_create();
    return *mutex != NULL ? ERR_OK : ERR_MEM;
}

void sys_mutex_lock(sys_mutex_t *mutex)
{
    (void)osal_mutex_lock(*mutex);
}

void sys_mutex_unlock(sys_mutex_t *mutex)
{
    (void)osal_mutex_unlock(*mutex);
}

void sys_mutex_free(sys_mutex_t *mutex)
{
    osal_mutex_destroy(*mutex);
    *mutex = NULL;
}

/* lwIP's short sections: a reference count, a flag of a socket. Several in each call, so a critical
 * section and not a mutex. The one that signals a semaphore wakes a waiter of lwIP's own select() or
 * poll(), which nothing calls: vfs/vfs_socket.c has the kernel's. */
static osal_spinlock_t s_protect = OSAL_SPINLOCK_INIT;

sys_prot_t sys_arch_protect(void)
{
    osal_critical_enter(&s_protect);
    return 0;
}

void sys_arch_unprotect(sys_prot_t level)
{
    (void)level;
    osal_critical_exit(&s_protect);
}

void sys_init(void)
{
}

/* --- mailboxes -------------------------------------------------------------------------- */

/* One place more than lwIP asks for, for the message that ends a connection: lwIP posts it once and
 * does not try again, so behind a full mailbox it would be lost and the reader would wait for ever. */
err_t sys_mbox_new(sys_mbox_t *mbox, int size)
{
    mbox->size = (uint32_t)size;
    mbox->queue = osal_queue_create(mbox->size + 1, sizeof(void *));
    return mbox->queue != NULL ? ERR_OK : ERR_MEM;
}

void sys_mbox_post(sys_mbox_t *mbox, void *msg)
{
    (void)osal_queue_send(mbox->queue, &msg, OSAL_WAIT_FOREVER);
}

err_t sys_mbox_trypost(sys_mbox_t *mbox, void *msg)
{
    err_t end;
    if (osal_queue_count(mbox->queue) >= mbox->size && !lwip_netconn_is_err_msg(msg, &end)) return ERR_MEM;
    return osal_queue_send(mbox->queue, &msg, 0) == 0 ? ERR_OK : ERR_MEM;
}

err_t sys_mbox_trypost_fromisr(sys_mbox_t *mbox, void *msg)
{
    bool woken = false;
    if (osal_queue_send_from_isr(mbox->queue, &msg, &woken) != 0) return ERR_MEM;
    return woken ? ERR_NEED_SCHED : ERR_OK;
}

static u32_t mbox_take(sys_mbox_t *mbox, void **msg, uint32_t ms)
{
    void *got = NULL;
    const int rc = osal_queue_receive(mbox->queue, &got, ms);
    if (msg != NULL) *msg = rc == 0 ? got : NULL;
    return rc == 0 ? 0 : SYS_ARCH_TIMEOUT;
}

u32_t sys_arch_mbox_fetch(sys_mbox_t *mbox, void **msg, u32_t timeout)
{
    return mbox_take(mbox, msg, wait_ms(timeout));
}

u32_t sys_arch_mbox_tryfetch(sys_mbox_t *mbox, void **msg)
{
    return mbox_take(mbox, msg, 0);
}

void sys_mbox_free(sys_mbox_t *mbox)
{
    if (mbox == NULL || !sys_mbox_valid(mbox)) return;
    LWIP_ASSERT("a mailbox is empty when it is freed", osal_queue_count(mbox->queue) == 0);
    osal_queue_destroy(mbox->queue);
    sys_mbox_set_invalid(mbox);
}

/* --- threads ---------------------------------------------------------------------------- */

sys_thread_t sys_thread_new(const char *name, lwip_thread_fn thread, void *arg, int stacksize, int prio)
{
    osal_task_t task = NULL;
    const osal_task_config_t cfg = {
        .name = name, .func = thread, .arg = arg,
        .stack_size = (uint32_t)stacksize, .priority = (uint8_t)prio,
        .core_id = OSAL_CORE_ANY,
    };
    return osal_task_create(&cfg, &task) == 0 ? task : NULL;
}

/* Which thread may call lwIP's core: the TCP/IP one, or with core locking the holder of the lock. */
bool sys_thread_tcpip(sys_thread_core_lock_t type)
{
    static sys_thread_t s_tcpip;
#if LWIP_TCPIP_CORE_LOCKING
    static sys_thread_t s_holder;
#endif
    switch (type) {
    case LWIP_CORE_IS_TCPIP_INITIALIZED:
        return s_tcpip != NULL;
    case LWIP_CORE_MARK_TCPIP_TASK:
        s_tcpip = osal_task_current();
        return true;
#if LWIP_TCPIP_CORE_LOCKING
    case LWIP_CORE_LOCK_MARK_HOLDER:
        s_holder = osal_task_current();
        return true;
    case LWIP_CORE_LOCK_UNMARK_HOLDER:
        s_holder = NULL;
        return true;
    case LWIP_CORE_LOCK_QUERY_HOLDER:
        return s_tcpip == NULL || s_holder == osal_task_current();
#else
    case LWIP_CORE_LOCK_QUERY_HOLDER:
        return s_tcpip == NULL || s_tcpip == osal_task_current();
#endif
    default:
        return false;
    }
}

/* --- time ------------------------------------------------------------------------------- */

u32_t sys_now(void)
{
    return osal_uptime_ms();
}

u32_t sys_jiffies(void)
{
    return osal_uptime_ms();
}
