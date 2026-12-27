#pragma once

/*
 * lwIP's operating system types over duneos/osal.h (lwIP's doc/sys_arch.txt); the functions are in
 * src/drivers/net/lwip_sys_arch.c. This directory comes before the SDK's port on lwIP's include
 * path, so every file that includes lwip/sys.h sees these.
 */

#include "duneos/osal.h"

#include <stdbool.h>
#include <string.h>

#ifdef __cplusplus
extern "C" {
#endif

/* lwIP embeds a semaphore in its structures and passes its address, which is its osal handle too. */
typedef osal_static_sem_t sys_sem_t;
typedef osal_mutex_t      sys_mutex_t;
typedef struct { osal_queue_t queue; uint32_t size; } sys_mbox_t;     /* of message pointers */
typedef osal_task_t       sys_thread_t;

#define LWIP_COMPAT_MUTEX 0

/* An all-zero semaphore is one that was not made; NULL is a task that had no memory for its own. */
static inline bool sys_sem_valid(const sys_sem_t *sem)
{
    static const sys_sem_t none;
    return sem != NULL && memcmp(sem, &none, sizeof(none)) != 0;
}
#define sys_sem_valid(sem)           sys_sem_valid(sem)
#define sys_sem_set_invalid(sem)     memset((sem), 0, sizeof(sys_sem_t))

#define sys_mutex_valid(mutex)       (*(mutex) != NULL)
#define sys_mutex_set_invalid(mutex) (*(mutex) = NULL)
#define sys_mbox_valid(mbox)         ((mbox)->queue != NULL)
#define sys_mbox_set_invalid(mbox)   ((mbox)->queue = NULL)

#define sys_msleep(ms)               osal_delay_ms(ms)

/* sys_mbox_trypost_fromisr: posted, and a task of higher priority woke. */
#define ERR_NEED_SCHED 123

/* The rest is what the lwipopts.h of ESP-IDF calls. */

sys_sem_t *sys_thread_sem_init(void);
sys_sem_t *sys_thread_sem_get(void);
void       sys_thread_sem_deinit(void);

typedef enum {
    LWIP_CORE_LOCK_QUERY_HOLDER,
    LWIP_CORE_LOCK_MARK_HOLDER,
    LWIP_CORE_LOCK_UNMARK_HOLDER,
    LWIP_CORE_MARK_TCPIP_TASK,
    LWIP_CORE_IS_TCPIP_INITIALIZED,
} sys_thread_core_lock_t;

bool sys_thread_tcpip(sys_thread_core_lock_t type);

#ifdef __cplusplus
}
#endif
