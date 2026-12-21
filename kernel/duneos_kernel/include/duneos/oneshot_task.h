#pragma once

#include <stddef.h>

#include "duneos/osal.h"

/* A short-lived kernel task on the internal heap, any core: 0 or -errno from osal_task_create. */
static inline int duneos_oneshot_start(const char *label, void (*func)(void *), size_t stack_bytes,
                                       int priority)
{
    osal_task_config_t cfg = {
        .name            = label,
        .func            = func,
        .arg             = NULL,
        .stack_size      = stack_bytes,
        .priority        = priority,
        .use_psram_stack = false,
        .core_id         = OSAL_CORE_ANY,
        .static_tcb      = NULL,
        .static_stack    = NULL,
    };
    return osal_task_create(&cfg, NULL);
}
