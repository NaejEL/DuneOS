/*
 * The host's stand-in for the kernel task the WiFi driver starts for the radio release. drv_wifi.c
 * is compiled with osal_task_create and osal_task_delete renamed to these, so the shipped dispatch
 * runs (the s_release state, the worker loop, the failure fallback). The task body runs inside the
 * start call: a suite reads the state of the world right after the call that dropped the last hold,
 * as it would after the task ended. test_wifi_release.c runs the same dispatch on a real thread.
 */
#include <errno.h>

#include "duneos/osal.h"

int host_release_task_starts;
int host_release_task_fail;

int host_release_task_create(const osal_task_config_t *cfg, osal_task_t *out_handle)
{
    (void)out_handle;
    if (host_release_task_fail) return -ENOMEM;
    host_release_task_starts++;
    cfg->func(cfg->arg);
    return 0;
}

void host_release_task_delete(osal_task_t handle)
{
    (void)handle;
}
