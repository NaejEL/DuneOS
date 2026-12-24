#include "duneos/supervisor_policy.h"
#include "duneos/abi.h"

#include <errno.h>
#include <string.h>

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

duneos_breaker_verdict_t duneos_supervisor_breaker_record(duneos_breaker_window_t *w,
                                                          int code, bool user_restart,
                                                          uint32_t uptime_ms,
                                                          uint32_t clean_min_uptime_ms,
                                                          uint32_t now_ms, uint32_t max,
                                                          uint32_t window_ms)
{
    duneos_breaker_verdict_t v = { false, false };

    if (code == 0 && (user_restart || uptime_ms >= clean_min_uptime_ms))
        return v;

    v.counted = true;
    if (w->count == 0 || (uint32_t)(now_ms - w->start_ms) > window_ms) {
        w->start_ms = now_ms;
        w->count    = 1;
    } else {
        w->count++;
    }
    v.tripped = w->count > max;
    return v;
}

duneos_exit_log_t duneos_supervisor_exit_log_level(bool foreground_child, int code,
                                                   bool followed_by_restart,
                                                   bool kernel_ended)
{
    if (!foreground_child)
        return (code == 0 && !followed_by_restart) ? DUNEOS_EXIT_LOG_INFO
                                                   : DUNEOS_EXIT_LOG_ERROR;
    if (code == 125 || code == 126 || code == 127)
        return kernel_ended ? DUNEOS_EXIT_LOG_ERROR : DUNEOS_EXIT_LOG_WARN;
    return DUNEOS_EXIT_LOG_DEBUG;
}

duneos_exit_log_t duneos_supervisor_fd_reclaim_log_level(bool stopped, bool was_pending,
                                                         bool forced)
{
    return (stopped && was_pending && !forced) ? DUNEOS_EXIT_LOG_DEBUG : DUNEOS_EXIT_LOG_WARN;
}

duneos_stop_verdict_t duneos_supervisor_stop_decide(bool pending, bool at_safe_point,
                                                    uint32_t pending_ms,
                                                    uint32_t grace_ms)
{
    if (!pending) return DUNEOS_STOP_WAIT;
    if (at_safe_point) return DUNEOS_STOP_EXIT;
    return pending_ms >= grace_ms ? DUNEOS_STOP_FORCE : DUNEOS_STOP_WAIT;
}

duneos_force_verdict_t duneos_supervisor_force_verdict(bool in_section,
                                                       uint32_t since_progress_ms)
{
    if (!in_section) return DUNEOS_FORCE_DELETE;
    return since_progress_ms >= DUNEOS_STOP_DEFER_MAX_MS ? DUNEOS_FORCE_LIVENESS
                                                         : DUNEOS_FORCE_REFUSE;
}

bool duneos_supervisor_stop_force_allowed(bool in_io_section, uint32_t pending_ms)
{
    (void)pending_ms;
    return !in_io_section;
}

bool duneos_supervisor_force_is_gated(int code)
{
    return code == 0 || code == 125;
}

duneos_force_tick_t duneos_stop_state_tick(duneos_stop_state_t *st, uint32_t now_ms)
{
    if (!st->pending || st->forced) return DUNEOS_FORCE_TICK_NONE;
    if (duneos_supervisor_stop_decide(true, false, (uint32_t)(now_ms - st->req_ms),
                                      DUNEOS_STOP_GRACE_MS) != DUNEOS_STOP_FORCE)
        return DUNEOS_FORCE_TICK_NONE;
    uint32_t from  = st->progress_ms - st->req_ms < 0x80000000u ? st->progress_ms : st->req_ms;
    uint32_t since = (uint32_t)(now_ms - from);
    switch (duneos_supervisor_force_verdict(st->depth > 0, since)) {
    case DUNEOS_FORCE_DELETE:
        st->forced = true;
        return DUNEOS_FORCE_TICK_POST;
    case DUNEOS_FORCE_LIVENESS:
        return DUNEOS_FORCE_TICK_LIVENESS;
    default:
        return DUNEOS_FORCE_TICK_NONE;
    }
}

void duneos_stop_state_posted(duneos_stop_state_t *st, bool ok)
{
    if (!ok) st->forced = false;
}

void duneos_wdt_posted(bool *crashed, bool ok)
{
    if (!ok) *crashed = false;
}

bool duneos_stop_state_overdue(const duneos_stop_state_t *st, uint32_t now_ms)
{
    return st->pending && (uint32_t)(now_ms - st->req_ms) >= DUNEOS_STOP_GRACE_MS;
}

bool duneos_stop_state_commit(duneos_stop_state_t *st)
{
    if (st->depth == 0) return true;
    st->forced = false;
    return false;
}

void duneos_stop_state_enter(duneos_stop_state_t *st, uint32_t now_ms)
{
    st->depth++;
    st->progress_ms = now_ms;
}

bool duneos_stop_state_leave(duneos_stop_state_t *st, uint32_t now_ms)
{
    if (st->depth) st->depth--;
    st->progress_ms = now_ms;
    return st->depth == 0;
}

duneos_force_verdict_t duneos_supervisor_wdt_verdict(bool fires, bool in_section,
                                                     uint32_t since_ms)
{
    if (!fires) return DUNEOS_FORCE_REFUSE;
    return duneos_supervisor_force_verdict(in_section, since_ms);
}

void duneos_stop_state_progress(duneos_stop_state_t *st, uint32_t now_ms)
{
    st->progress_ms = now_ms;
}

bool duneos_supervisor_exit_is_immediate(int code)
{
    return code == 125 || code == 126 || code == 127;
}

int duneos_supervisor_stop_code(bool ctrl_c)
{
    return ctrl_c ? 130 : 143;
}

void duneos_recover_start(duneos_recover_t *r, bool have_home, bool caller_is_home)
{
    r->step           = DUNEOS_RECOVER_CALLER;
    r->have_home      = have_home;
    r->caller_is_home = caller_is_home;
}

static duneos_recover_step_t after_caller(const duneos_recover_t *r)
{
    return (r->have_home && !r->caller_is_home) ? DUNEOS_RECOVER_HOME
                                                : DUNEOS_RECOVER_FALLBACK;
}

duneos_recover_step_t duneos_recover_after(duneos_recover_t *r, int err)
{
    switch (r->step) {
    case DUNEOS_RECOVER_CALLER:
        r->step = (err == -ENOMEM) ? DUNEOS_RECOVER_CALLER_AGAIN : after_caller(r);
        break;
    case DUNEOS_RECOVER_CALLER_AGAIN:
        r->step = after_caller(r);
        break;
    case DUNEOS_RECOVER_HOME:
        r->step = DUNEOS_RECOVER_FALLBACK;
        break;
    default:
        r->step = DUNEOS_RECOVER_GIVE_UP;
        break;
    }
    return r->step;
}

bool duneos_recover_limbo_expired(uint32_t since_ms, uint32_t now_ms,
                                  bool foreground_running)
{
    return !foreground_running && (uint32_t)(now_ms - since_ms) >= DUNEOS_RECOVER_LIMBO_MS;
}

bool duneos_recover_screen_dismissed(int exit_code)
{
    return exit_code == 0;
}

bool duneos_recover_slot_is_foreground(bool active, uint32_t perms, bool display_held)
{
    return active && (perms & DUNEOS_PERM_FB) != 0 && display_held;
}

bool duneos_recover_is_display_node(const char *path, const char *spidev)
{
    if (!path || strncmp(path, "/dev/", 5) != 0) return false;
    const char *n = path + 5;
    if (n[0] == 'f' && n[1] == 'b' && n[2] >= '0' && n[2] <= '9') return true;
    return spidev && strcmp(n, spidev) == 0;
}
