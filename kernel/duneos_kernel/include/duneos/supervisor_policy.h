#pragma once

#include <stdbool.h>
#include <stdint.h>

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

typedef enum {
    DUNEOS_SVC_REQ_RESTART,
    DUNEOS_SVC_REQ_STOP,
} duneos_svc_request_t;

/*
 * Whether a restart or stop by name may post its forced exit (SUP-02).
 * `found`: an active slot has that name, a stopped record does not count.
 * `has_task`: its task exists; a slot still loading has none, and an exit for
 * a NULL task would make the supervisor delete itself. `is_self`: it is the
 * caller's own slot, which only a stop refuses.
 * 0, or -EINVAL for a NULL or empty name, -ENOENT, -EBUSY (stop on itself),
 * -EAGAIN (still loading), in that order of precedence.
 */
int duneos_supervisor_target_check(duneos_svc_request_t req, const char *name,
                                   bool found, bool has_task, bool is_self);

/*
 * Whether an exit message still targets its slot's running instance (SUP-02).
 * A relaunch reuses the slot's TCB, so the task handle alone cannot tell a
 * message for the instance it was posted against from one for the next.
 * Generations wrap; only equality is meaningful.
 */
bool duneos_supervisor_exit_current(uint32_t msg_gen, uint32_t slot_gen);

/*
 * Whether the software WDT kills a slot on this check (SUP-02): it is active,
 * has a task (a slot still loading has none), is not already being killed,
 * has a timeout, and `now - last_kick` (ticks, wrap-safe) reached it.
 */
bool duneos_supervisor_wdt_fires(bool active, bool has_task, bool crashed,
                                 uint32_t timeout_ticks, uint32_t last_kick,
                                 uint32_t now);

/*
 * Restart circuit breaker window (SUP-03). `count` exits counted since
 * `start_ms`; 0 means no window is open.
 */
typedef struct {
    uint32_t start_ms;
    uint32_t count;
} duneos_breaker_window_t;

typedef struct {
    bool counted;
    bool tripped;
} duneos_breaker_verdict_t;

/*
 * Records an exit that leads to a restart against the breaker (SUP-03).
 * It counts when `code` is non-zero, or when it is 0, not requested by the
 * user (`user_restart`: `restart <name>`), and the instance ran less than
 * `clean_min_uptime_ms`: a loop, not a person typing `exit`. A counted exit
 * opens a new window when none is open or the last one is older than
 * `window_ms`; an exit that does not count leaves `w` untouched. Trips once
 * more than `max` exits count inside one window. Times are in ms on one
 * wrapping uint32 clock.
 */
duneos_breaker_verdict_t duneos_supervisor_breaker_record(duneos_breaker_window_t *w,
                                                          int code, bool user_restart,
                                                          uint32_t uptime_ms,
                                                          uint32_t clean_min_uptime_ms,
                                                          uint32_t now_ms, uint32_t max,
                                                          uint32_t window_ms);

/*
 * How the supervisor logs an exit (SHELL-SPAWN-01). A foreground child (the
 * shell's command) that ends on its own, with whatever code, or by a requested
 * stop is routine: debug level. The kernel's own kill codes (125 WDT, 126 stack
 * overflow, 127 CPU exception) are errors for it as for every service, and so
 * is every exit of a slot that is not a foreground child, except a clean exit
 * (code 0) that is not followed by a restart or a tripped breaker: a one-shot
 * service finishing its job is information, not a fault.
 */
typedef enum {
    DUNEOS_EXIT_LOG_DEBUG,
    DUNEOS_EXIT_LOG_INFO,
    DUNEOS_EXIT_LOG_WARN,
    DUNEOS_EXIT_LOG_ERROR,
} duneos_exit_log_t;

/*
 * `kernel_ended` is the supervisor's own verdict that it killed the task (WDT,
 * stack overflow, CPU exception). A foreground child that calls exit() with 125,
 * 126 or 127 on its own is relaying a status, as `sh` does when the last command
 * of a line it was handed is not found: the operator already read that on the
 * terminal, so the log line is a warning, not a fault of the child.
 */
duneos_exit_log_t duneos_supervisor_exit_log_level(bool foreground_child, int code,
                                                   bool followed_by_restart,
                                                   bool kernel_ended);

/*
 * An app that is stopped at a safe point leaves from inside a wrapper, so it
 * cannot close what it holds: the supervisor's reclaim of its fds is the
 * designed teardown, a debug line. An app that ends on its own, or whose stop
 * was forced, left them open: a warning.
 */
duneos_exit_log_t duneos_supervisor_fd_reclaim_log_level(bool stopped, bool was_pending,
                                                         bool forced);

/*
 * A stop is a request, completed at a safe point (TWDT-01, ADR 060). The
 * target leaves through its normal exit path from the kernel's select/sleep/
 * recv wrappers, where it holds no driver lock and has no transfer in flight;
 * the supervisor deletes it only when none is reached inside the grace period.
 */
#define DUNEOS_STOP_GRACE_MS 1000u

/* POSIX-07: how long an exiting app's reap waits for a thread that has not yet
 * recorded its task, before the app's memory is freed regardless. */
#define DUNEOS_THREAD_REAP_WAIT_MS 100

/* MAIN-FIX-01 G5: how long the reap lets a thread asked to leave reach a safe
 * point before deleting it: a deleted pthread task leaves ESP-IDF's pthread
 * record and start-argument block allocated for good. */
#define DUNEOS_THREAD_EXIT_WAIT_MS 50

/* POSIX-03: a blocking wait of an app's own task (cond var, semaphore, join,
 * sleep) is cut into slices of this length; the task reaches a safe point
 * between two of them, so a stop completes well inside the grace period. */
#define DUNEOS_STOP_SLICE_MS 50u

typedef enum {
    DUNEOS_STOP_WAIT,    /* no stop pending, or still inside the grace period */
    DUNEOS_STOP_EXIT,    /* the task is at a safe point: it leaves by itself */
    DUNEOS_STOP_FORCE,   /* grace elapsed away from a safe point: delete it */
} duneos_stop_verdict_t;

/* `pending_ms`: time since the stop was requested (wrap-safe by the caller). */
duneos_stop_verdict_t duneos_supervisor_stop_decide(bool pending, bool at_safe_point,
                                                    uint32_t pending_ms,
                                                    uint32_t grace_ms);

/*
 * SHOTS-01 (ADR 060 addendum): a task inside a kernel I/O section on /sd holds the
 * FAT mutex, the SD command-stream lock or an SD command's liveness section; a
 * delete there leaves them owned by a dead task and the next SD access reboots the
 * board. The force waits for the section to end, never past DUNEOS_STOP_DEFER_MAX_MS
 * from the request (one SD command is bounded by 2 s, the liveness budget is 5 s).
 * The radio release (drv_wifi.c radio_teardown) is such a section too: esp_wifi_stop
 * and esp_wifi_deinit, about a second; drv_wifi.c asserts the bound covers it. Its drain
 * of a call still inside the radio (up to 6 s) is not part of the section: it polls a
 * pending stop and gives up, so it never outlasts this bound.
 */
#define DUNEOS_STOP_DEFER_MAX_MS 4000u

bool duneos_supervisor_stop_force_allowed(bool in_io_section, uint32_t pending_ms);

/* Crash (127), stack overflow (126) and app WDT (125) never wait for a safe
 * point: the task cannot be trusted to reach one. */
bool duneos_supervisor_exit_is_immediate(int code);

/* The code a stop carries: 130 for Ctrl-C (duneos_child_stop), else 143. */
int duneos_supervisor_stop_code(bool ctrl_c);

/*
 * After a handoff leaves no foreground app (BENCH-FIX-01, ADR 031 addendum): the
 * supervisor is the only code still resident, so it decides, in this order: the
 * caller (one more try after DUNEOS_RECOVER_ENOMEM_WAIT_MS on -ENOMEM, because the
 * radio teardown frees memory late), the home app (the first app of the boot that
 * handed off and that init started with restart: always), the fallback screen.
 * If even that does not load, the board waits for another exit to retry the home
 * app and restarts after DUNEOS_RECOVER_LIMBO_MS with no foreground app.
 * The same ladder serves a child that fails to load, a parent that fails to
 * return, and a home app whose own restart fails.
 */
#define DUNEOS_RECOVER_APP_PATH      "/bin/recover.dap"
#define DUNEOS_RECOVER_ENOMEM_WAIT_MS 500u
#define DUNEOS_RECOVER_LIMBO_MS      10000u

typedef enum {
    DUNEOS_RECOVER_CALLER,        /* the app that should be on screen */
    DUNEOS_RECOVER_CALLER_AGAIN,  /* the same, once more, after ENOMEM_WAIT_MS */
    DUNEOS_RECOVER_HOME,
    DUNEOS_RECOVER_FALLBACK,
    DUNEOS_RECOVER_GIVE_UP,       /* nothing loads: limbo */
} duneos_recover_step_t;

typedef struct {
    duneos_recover_step_t step;   /* the step to run next */
    bool                  have_home;
    bool                  caller_is_home;
} duneos_recover_t;

void duneos_recover_start(duneos_recover_t *r, bool have_home, bool caller_is_home);

/* `err`: the result of the step that was just run (negative errno). Returns the
 * next step, also stored in r->step. */
duneos_recover_step_t duneos_recover_after(duneos_recover_t *r, int err);

/* Whether limbo (entered at `since_ms`) ends in a board restart now. All times in
 * ms on one wrapping uint32 clock. */
bool duneos_recover_limbo_expired(uint32_t since_ms, uint32_t now_ms,
                                  bool foreground_running);

/* Whether the fallback screen left because a key was pressed (exit 0) and not because it
 * could not open the panel or the keys (any other exit): only the first goes to the home
 * app, the second would loop through home, fallback, home and never reach limbo. */
bool duneos_recover_screen_dismissed(int exit_code);

/* Whether a running slot counts as the app on screen for limbo: one that holds the
 * FB permission. A daemon an app started (wifi_daemon, hostapd) is RESTART_NO like a
 * foreground child, so the restart policy cannot tell them apart. */
bool duneos_recover_slot_is_foreground(bool active, uint32_t perms);
