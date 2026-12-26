#pragma once
#include <time.h>

typedef unsigned int sem_t;

#define SEM_VALUE_MAX 0x7FFF

int sem_init(sem_t *sem, int pshared, unsigned value);
int sem_destroy(sem_t *sem);
int sem_post(sem_t *sem);
int sem_wait(sem_t *sem);
int sem_trywait(sem_t *sem);
int sem_timedwait(sem_t *sem, const struct timespec *abstime);
int sem_getvalue(sem_t *sem, int *value);
