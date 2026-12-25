/* Sizes of the scheduler's objects on the target, read from the symbol sizes of the object (figures.py). */
#include "dsched_internal.h"

char probe_task[sizeof(dsched_task_t)];
char probe_sem[sizeof(dsched_sem_t)];
char probe_mutex[sizeof(dsched_mutex_t)];
char probe_queue[sizeof(dsched_queue_t)];
char probe_timer[sizeof(dsched_timer_t)];
char probe_evgrp[sizeof(dsched_evgrp_t)];
char probe_core[sizeof(dsched_core_t)];
