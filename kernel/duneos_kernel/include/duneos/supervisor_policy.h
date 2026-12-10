#pragma once

#include <stdbool.h>

/*
 * The supervisor's "what happens after this exit?" decision (SVC-01).
 *
 * Pure: no ESP-IDF, no FreeRTOS, so tests/host/test_svc_policy.c compiles the
 * shipped source. supervisor.c gathers the inputs under its lock and acts on
 * the answer; the circuit breaker then applies to RESTART only.
 */

/*
 * Restart policy for services launched via duneos_supervisor_launch_policy().
 * RESTART_NO    — service exits and is not relaunched (default).
 * RESTART_ALWAYS — relaunched unconditionally on exit, regardless of exit code.
 * RESTART_ON_FAILURE — relaunched only when exit code != 0.
 *
 * A service stopped by duneos_supervisor_stop_by_name() is not relaunched
 * whatever its policy. wait_all() returns once no app is running and no
 * restart is pending, so it can return after the last service is stopped.
 */
typedef enum {
    DUNEOS_RESTART_NO         = 0,
    DUNEOS_RESTART_ALWAYS     = 1,
    DUNEOS_RESTART_ON_FAILURE = 2,
} duneos_restart_policy_t;

typedef enum {
    DUNEOS_EXIT_ACTION_NONE,     /* the slot is released */
    DUNEOS_EXIT_ACTION_RESTART,  /* relaunch with the same path and policy */
    DUNEOS_EXIT_ACTION_HANDOFF,  /* ADR 031: launch the pending chain child instead */
    DUNEOS_EXIT_ACTION_STOPPED,  /* stopped by name: stays down, record kept for start */
} duneos_exit_action_t;

/*
 * A stop wins over everything, the pending handoff included. Otherwise a
 * pending handoff wins over any restart, and a restart happens when
 * `force_restart` is set, the policy is ALWAYS, or the policy is ON_FAILURE
 * and `code` is non-zero.
 */
duneos_exit_action_t duneos_supervisor_exit_action(duneos_restart_policy_t policy,
                                                   int code, bool stopped,
                                                   bool force_restart,
                                                   bool handoff);
