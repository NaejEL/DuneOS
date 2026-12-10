#include "duneos/supervisor_policy.h"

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
