/* POSIX semaphores over the OSAL: a sem_t is the address of the OSAL's. */
#include <errno.h>
#include <semaphore.h>
#include <stdint.h>

#include "duneos/osal.h"
#include "posix_task.h"

#define SEM(s) ((osal_sem_t)(uintptr_t)*(s))

static int result(int rc)
{
    if (rc == 0) return 0;
    errno = -rc;
    return -1;
}

int sem_init(sem_t *sem, int pshared, unsigned value)
{
    if (!sem || value > SEM_VALUE_MAX) return result(-EINVAL);
    if (pshared) return result(-ENOSYS);
    osal_sem_t s = osal_sem_create_counting(SEM_VALUE_MAX, value);
    if (!s) return result(-ENOSPC);
    *sem = (sem_t)(uintptr_t)s;
    return 0;
}

int sem_destroy(sem_t *sem)
{
    if (!sem || !*sem) return result(-EINVAL);
    osal_sem_destroy(SEM(sem));
    *sem = 0;
    return 0;
}

int sem_post(sem_t *sem)
{
    return result(sem ? osal_sem_give(SEM(sem)) : -EINVAL);
}

int sem_wait(sem_t *sem)
{
    return result(sem ? osal_sem_take(SEM(sem), OSAL_WAIT_FOREVER) : -EINVAL);
}

int sem_trywait(sem_t *sem)
{
    int rc = sem ? osal_sem_take(SEM(sem), 0) : -EINVAL;
    return result(rc == -ETIMEDOUT || rc == -EBUSY ? -EAGAIN : rc);
}

int sem_timedwait(sem_t *sem, const struct timespec *abstime)
{
    return result(sem && abstime ? osal_sem_take(SEM(sem), posix_ms_until(abstime)) : -EINVAL);
}

int sem_getvalue(sem_t *sem, int *value)
{
    if (!sem || !*sem || !value) return result(-EINVAL);
    *value = (int)osal_sem_count(SEM(sem));
    return 0;
}
