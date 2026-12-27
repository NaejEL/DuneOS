#pragma once
typedef void *osal_task_t;
osal_task_t osal_task_current(void);
const char *osal_task_name(osal_task_t handle);
