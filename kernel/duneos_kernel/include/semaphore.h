#pragma once

/*
 * <semaphore.h> for apps: the toolchain's PicoLibc has none. The kernel's
 * semaphores are ESP-IDF's, whose sem_t is an unsigned handle, so an app and
 * the kernel agree on this type (tools/dbt/libc_layout.json records it).
 * Named semaphores (sem_open, sem_close, sem_unlink) are not provided.
 */

#include <time.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef unsigned int sem_t;

#define SEM_VALUE_MAX 0x7FFF

int sem_init(sem_t *sem, int pshared, unsigned value);
int sem_destroy(sem_t *sem);
int sem_post(sem_t *sem);
int sem_wait(sem_t *sem);
int sem_trywait(sem_t *sem);
int sem_timedwait(sem_t *sem, const struct timespec *abstime);
int sem_getvalue(sem_t *sem, int *sval);

#ifdef __cplusplus
}
#endif
