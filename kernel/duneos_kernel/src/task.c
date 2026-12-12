#include "duneos/task.h"

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "duneos/osal.h"

#include <errno.h>

/* The real task path on target is supervisor.c (app tasks); this helper has no
 * callers in the tree and is not in the symbol table. It still routes through
 * OSAL so the stack size is passed in BYTES (the former static-create here
 * divided by sizeof(StackType_t), i.e. treated it as words). */
esp_err_t duneos_task_create(const duneos_task_config_t *cfg,
                              duneos_task_handle_t       *out_handle)
{
    if (!cfg || !cfg->func) {
        return ESP_ERR_INVALID_ARG;
    }

    osal_task_config_t ocfg = {
        .name            = cfg->name,
        .func            = cfg->func,
        .arg             = cfg->arg,
        .stack_size      = cfg->stack_size,   /* bytes */
        .priority        = cfg->priority,
        .use_psram_stack = cfg->use_psram_stack,
        .core_id         = OSAL_CORE_ANY,
        .static_tcb      = NULL,               /* OSAL owns TCB + aligned stack */
        .static_stack    = NULL,
    };

    int rc = osal_task_create_static(&ocfg, (osal_task_t *)out_handle);
    if (rc == 0)       return ESP_OK;
    if (rc == -EINVAL) return ESP_ERR_INVALID_ARG;
    return ESP_ERR_NO_MEM;
}

void duneos_task_delete(duneos_task_handle_t handle)
{
    vTaskDelete((TaskHandle_t)handle);
}

void duneos_task_yield(void)
{
    taskYIELD();
}

void duneos_task_suspend(duneos_task_handle_t handle)
{
    vTaskSuspend((TaskHandle_t)handle);
}

void duneos_task_resume(duneos_task_handle_t handle)
{
    vTaskResume((TaskHandle_t)handle);
}

void duneos_task_delay_ms(uint32_t ms)
{
    vTaskDelay(pdMS_TO_TICKS(ms));
}
