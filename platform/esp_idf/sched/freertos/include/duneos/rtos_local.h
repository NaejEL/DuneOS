/*
 * duneos/rtos_local.h — what an ESP-IDF image keeps with every task, whoever made it: a driver may notify or name a
 * task that DuneOS created, and pthread's keys hang on the task that calls. Included by the OSAL backend header of
 * a build that answers FreeRTOS's API over dsched.
 */
#pragma once

#include <stdint.h>

#include "duneos/dsched.h"

#define RTOS_NAME_MAX 16

typedef struct {
    void         *keys, *thread;          /* kernel/duneos_posix/src/pthread.c */
    uint8_t       place_prio, place_core; /* osal_thread_place_next(): 0 for the default; the core + 1, 0 for any */
#ifndef ESP_PLATFORM
    void         *tls;                    /* FreeRTOS's thread-local pointer 0, for the PC tests only */
#endif
    uint32_t      note;                   /* the notification value and state: under the scheduler's lock, rtos_task.c */
    uint8_t       note_state;
    char          name[RTOS_NAME_MAX];
} osal_task_local_t;

/* Called by osal_dsched.c before the task can run. Returns the name to give the scheduler. */
static inline const char *osal_task_local_init(osal_task_local_t *l, const char *name)
{
    *l = (osal_task_local_t){ 0 };
    for (unsigned i = 0; name != NULL && name[i] != '\0' && i + 1u < RTOS_NAME_MAX; i++) {
        l->name[i] = name[i];
    }
    return l->name;
}
