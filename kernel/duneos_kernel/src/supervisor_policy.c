#include "duneos/supervisor_policy.h"

#include <errno.h>

duneos_exit_action_t duneos_supervisor_exit_action(duneos_restart_policy_t policy,
                                                   int code, bool stopped,
                                                   bool force_restart,
                                                   bool handoff)
{
    if (stopped) return DUNEOS_EXIT_ACTION_STOPPED;
    if (handoff) return DUNEOS_EXIT_ACTION_HANDOFF;
    if (force_restart ||
        policy == DUNEOS_RESTART_ALWAYS ||
        (policy == DUNEOS_RESTART_ON_FAILURE && code != 0))
        return DUNEOS_EXIT_ACTION_RESTART;
    return DUNEOS_EXIT_ACTION_NONE;
}

int duneos_supervisor_target_check(duneos_svc_request_t req, const char *name,
                                   bool found, bool has_task, bool is_self)
{
    if (!name || !name[0]) return -EINVAL;
    if (!found) return -ENOENT;
    if (req == DUNEOS_SVC_REQ_STOP && is_self) return -EBUSY;
    if (!has_task) return -EAGAIN;
    return 0;
}

bool duneos_supervisor_exit_current(uint32_t msg_gen, uint32_t slot_gen)
{
    return msg_gen == slot_gen;
}

bool duneos_supervisor_wdt_fires(bool active, bool has_task, bool crashed,
                                 uint32_t timeout_ticks, uint32_t last_kick,
                                 uint32_t now)
{
    if (!active || !has_task || crashed || !timeout_ticks) return false;
    return (uint32_t)(now - last_kick) >= timeout_ticks;
}
