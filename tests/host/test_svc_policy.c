/*
 * kernel/duneos_kernel/src/supervisor_policy.c — the restart-after-exit
 * decision (SVC-01), compiled from the shipped source.
 */

#include <errno.h>
#include <stdint.h>

#include "duneos/supervisor_policy.h"
#include "duneos/abi.h"
#include "tassert.h"

/* supervisor.c before SVC-01, verbatim in substance: the reference a run
 * without a stop must keep matching. */
static bool legacy_should_restart(duneos_restart_policy_t policy, int code,
                                  bool force_restart, bool handoff)
{
    bool r = force_restart ||
             (policy == DUNEOS_RESTART_ALWAYS) ||
             (policy == DUNEOS_RESTART_ON_FAILURE && code != 0);
    if (handoff) r = false;
    return r;
}

static void test_matrix(void)
{
    static const duneos_restart_policy_t policies[] = {
        DUNEOS_RESTART_NO, DUNEOS_RESTART_ALWAYS, DUNEOS_RESTART_ON_FAILURE,
    };
    static const int codes[] = { 0, 1, -1, 125, 126, 127 };
    int cases = 0;

    for (size_t p = 0; p < sizeof(policies) / sizeof(policies[0]); p++)
    for (size_t c = 0; c < sizeof(codes) / sizeof(codes[0]); c++)
    for (int stopped = 0; stopped < 2; stopped++)
    for (int force = 0; force < 2; force++)
    for (int handoff = 0; handoff < 2; handoff++) {
        duneos_exit_action_t a = duneos_supervisor_exit_action(
            policies[p], codes[c], stopped, force, handoff);
        cases++;

        if (stopped) {
            CHECK_INT(a, DUNEOS_EXIT_ACTION_STOPPED);
            continue;
        }
        if (handoff) {
            CHECK_INT(a, DUNEOS_EXIT_ACTION_HANDOFF);
            CHECK(!legacy_should_restart(policies[p], codes[c], force, handoff));
            continue;
        }
        if (force) CHECK_INT(a, DUNEOS_EXIT_ACTION_RESTART);
        CHECK_INT(a == DUNEOS_EXIT_ACTION_RESTART,
                  legacy_should_restart(policies[p], codes[c], force, handoff));
        CHECK(a == DUNEOS_EXIT_ACTION_RESTART || a == DUNEOS_EXIT_ACTION_NONE);
    }
    CHECK_INT(cases, 3 * 6 * 2 * 2 * 2);
}

static void test_named_cases(void)
{
    CHECK_INT(duneos_supervisor_exit_action(DUNEOS_RESTART_NO, 0, false, false, false),
              DUNEOS_EXIT_ACTION_NONE);
    CHECK_INT(duneos_supervisor_exit_action(DUNEOS_RESTART_NO, 1, false, false, false),
              DUNEOS_EXIT_ACTION_NONE);
    CHECK_INT(duneos_supervisor_exit_action(DUNEOS_RESTART_ALWAYS, 0, false, false, false),
              DUNEOS_EXIT_ACTION_RESTART);
    CHECK_INT(duneos_supervisor_exit_action(DUNEOS_RESTART_ON_FAILURE, 0, false, false, false),
              DUNEOS_EXIT_ACTION_NONE);
    CHECK_INT(duneos_supervisor_exit_action(DUNEOS_RESTART_ON_FAILURE, 3, false, false, false),
              DUNEOS_EXIT_ACTION_RESTART);
    /* `restart <name>` on a restart: no service. */
    CHECK_INT(duneos_supervisor_exit_action(DUNEOS_RESTART_NO, 0, false, true, false),
              DUNEOS_EXIT_ACTION_RESTART);
    /* `stop` on an always service, and racing a queued `restart`. */
    CHECK_INT(duneos_supervisor_exit_action(DUNEOS_RESTART_ALWAYS, 0, true, false, false),
              DUNEOS_EXIT_ACTION_STOPPED);
    CHECK_INT(duneos_supervisor_exit_action(DUNEOS_RESTART_ALWAYS, 0, true, true, false),
              DUNEOS_EXIT_ACTION_STOPPED);
    /* A stopped parent with a pending handoff does not launch its child. */
    CHECK_INT(duneos_supervisor_exit_action(DUNEOS_RESTART_ALWAYS, 0, true, false, true),
              DUNEOS_EXIT_ACTION_STOPPED);
    CHECK_INT(duneos_supervisor_exit_action(DUNEOS_RESTART_ALWAYS, 0, false, false, true),
              DUNEOS_EXIT_ACTION_HANDOFF);
}

/* SUP-02: the refusal table restart_by_name and stop_by_name share. */
static void test_target_check(void)
{
    /* restart */
    CHECK_INT(duneos_supervisor_target_check(DUNEOS_SVC_REQ_RESTART, NULL, true, true, false),
              -EINVAL);
    CHECK_INT(duneos_supervisor_target_check(DUNEOS_SVC_REQ_RESTART, "", true, true, false),
              -EINVAL);
    CHECK_INT(duneos_supervisor_target_check(DUNEOS_SVC_REQ_RESTART, "svc", false, false, false),
              -ENOENT);
    CHECK_INT(duneos_supervisor_target_check(DUNEOS_SVC_REQ_RESTART, "svc", true, false, false),
              -EAGAIN);
    CHECK_INT(duneos_supervisor_target_check(DUNEOS_SVC_REQ_RESTART, "svc", true, true, false),
              0);
    /* A shell restarting itself is a valid request (SUP-02 Q3). */
    CHECK_INT(duneos_supervisor_target_check(DUNEOS_SVC_REQ_RESTART, "svc", true, true, true),
              0);

    /* stop: SVC-01's codes, unchanged. */
    CHECK_INT(duneos_supervisor_target_check(DUNEOS_SVC_REQ_STOP, NULL, true, true, false),
              -EINVAL);
    CHECK_INT(duneos_supervisor_target_check(DUNEOS_SVC_REQ_STOP, "", true, true, false),
              -EINVAL);
    CHECK_INT(duneos_supervisor_target_check(DUNEOS_SVC_REQ_STOP, "svc", false, false, false),
              -ENOENT);
    CHECK_INT(duneos_supervisor_target_check(DUNEOS_SVC_REQ_STOP, "svc", true, true, true),
              -EBUSY);
    CHECK_INT(duneos_supervisor_target_check(DUNEOS_SVC_REQ_STOP, "svc", true, false, false),
              -EAGAIN);
    CHECK_INT(duneos_supervisor_target_check(DUNEOS_SVC_REQ_STOP, "svc", true, true, false),
              0);
}

static void test_exit_generation(void)
{
    CHECK(duneos_supervisor_exit_current(0, 0));
    CHECK(duneos_supervisor_exit_current(7, 7));
    CHECK(!duneos_supervisor_exit_current(7, 8));
    CHECK(!duneos_supervisor_exit_current(8, 7));

    /* Across the wrap: the instance after UINT32_MAX is generation 0. */
    uint32_t last = UINT32_MAX;
    uint32_t next = last;
    next++;
    CHECK_INT(next, 0);
    CHECK(duneos_supervisor_exit_current(last, last));
    CHECK(!duneos_supervisor_exit_current(last, next));
    CHECK(!duneos_supervisor_exit_current(next, last));
    CHECK(duneos_supervisor_exit_current(next, next));
}

static void test_wdt_fires(void)
{
    CHECK(duneos_supervisor_wdt_fires(true, true, false, 100, 0, 100));
    CHECK(duneos_supervisor_wdt_fires(true, true, false, 100, 0, 250));
    CHECK(!duneos_supervisor_wdt_fires(true, true, false, 100, 0, 99));
    /* Each guard alone keeps it quiet. */
    CHECK(!duneos_supervisor_wdt_fires(false, true, false, 100, 0, 500));
    CHECK(!duneos_supervisor_wdt_fires(true, false, false, 100, 0, 500)); /* loading */
    CHECK(!duneos_supervisor_wdt_fires(true, true, true, 100, 0, 500));
    CHECK(!duneos_supervisor_wdt_fires(true, true, false, 0, 0, 500));
    /* The tick count wraps between the kick and the check. */
    CHECK(duneos_supervisor_wdt_fires(true, true, false, 100, UINT32_MAX - 49, 50));
    CHECK(!duneos_supervisor_wdt_fires(true, true, false, 100, UINT32_MAX - 49, 48));
}

#define BRK_MAX       3u
#define BRK_WINDOW    30000u
#define BRK_MIN_UP    1000u

static duneos_breaker_verdict_t brk(duneos_breaker_window_t *w, int code, bool user,
                                    uint32_t uptime, uint32_t now)
{
    return duneos_supervisor_breaker_record(w, code, user, uptime, BRK_MIN_UP, now,
                                            BRK_MAX, BRK_WINDOW);
}

/* The board scenario: `exit` typed every 2.5 s into a shell under ALWAYS. */
static void test_breaker_user_exit(void)
{
    duneos_breaker_window_t w = { 0 };
    for (uint32_t i = 0; i < 12; i++) {
        duneos_breaker_verdict_t v = brk(&w, 0, false, BRK_MIN_UP + 1500, 1000 + i * 2500);
        CHECK(!v.counted);
        CHECK(!v.tripped);
        CHECK_INT(w.count, 0);
    }
    /* Exactly at the minimum is already a person. */
    CHECK(!brk(&w, 0, false, BRK_MIN_UP, 50000).counted);
    CHECK_INT(w.count, 0);
}

static void test_breaker_user_restart(void)
{
    duneos_breaker_window_t w = { 0 };
    for (uint32_t i = 0; i < 10; i++) {
        duneos_breaker_verdict_t v = brk(&w, 0, true, 0, 1000 + i * 100);
        CHECK(!v.counted);
        CHECK(!v.tripped);
    }
    CHECK_INT(w.count, 0);
    /* Q3: a non-zero code counts even when the user asked for the restart. */
    CHECK(brk(&w, 1, true, 0, 5000).counted);
    CHECK_INT(w.count, 1);
}

static void test_breaker_crash_loop(void)
{
    static const int codes[] = { 1, 125, 126, 127 };
    for (size_t c = 0; c < sizeof(codes) / sizeof(codes[0]); c++) {
        duneos_breaker_window_t w = { 0 };
        for (uint32_t i = 0; i < 3; i++) {
            duneos_breaker_verdict_t v = brk(&w, codes[c], false, 5000, 1000 + i * 9000);
            CHECK(v.counted);
            CHECK(!v.tripped);
        }
        duneos_breaker_verdict_t v = brk(&w, codes[c], false, 5000, 1000 + 29999);
        CHECK(v.counted);
        CHECK(v.tripped);

        /* The 4th lands more than 30 s after the first: a new window opens. */
        duneos_breaker_verdict_t slow = { 0 };
        w = (duneos_breaker_window_t){ 0 };
        for (uint32_t i = 0; i < 3; i++)
            slow = brk(&w, codes[c], false, 0, 1000 + i * 10000);
        CHECK(!slow.tripped);
        slow = brk(&w, codes[c], false, 0, 1000 + BRK_WINDOW + 1);
        CHECK(slow.counted);
        CHECK(!slow.tripped);
        CHECK_INT(w.count, 1);
        CHECK_INT(w.start_ms, 1000 + BRK_WINDOW + 1);
    }
}

/* btn_gpio on a board without buttons: app_main is duneos_exit(0). */
static void test_breaker_instant_clean_exit(void)
{
    duneos_breaker_window_t w = { 0 };
    duneos_breaker_verdict_t v;
    for (uint32_t i = 0; i < 3; i++) {
        v = brk(&w, 0, false, 3, 100 + i * 50);
        CHECK(v.counted);
        CHECK(!v.tripped);
    }
    v = brk(&w, 0, false, BRK_MIN_UP - 1, 400);
    CHECK(v.counted);
    CHECK(v.tripped);
}

static void test_breaker_uncounted_keeps_window(void)
{
    duneos_breaker_window_t w = { 0 };
    CHECK(!brk(&w, 127, false, 5000, 1000).tripped);
    CHECK(!brk(&w, 127, false, 5000, 3000).tripped);
    duneos_breaker_window_t before = w;
    duneos_breaker_verdict_t v = brk(&w, 0, false, 5000, 5000);
    CHECK(!v.counted);
    CHECK_INT(w.count, before.count);
    CHECK_INT(w.start_ms, before.start_ms);
    CHECK(!brk(&w, 127, false, 5000, 7000).tripped);
    CHECK(brk(&w, 127, false, 5000, 9000).tripped);
}

static void test_breaker_clock_wrap(void)
{
    duneos_breaker_window_t w = { 0 };
    uint32_t t0 = UINT32_MAX - 1000;
    CHECK(!brk(&w, 1, false, 0, t0).tripped);
    CHECK(!brk(&w, 1, false, 0, t0 + 2000).tripped);   /* wrapped: 999 */
    CHECK(!brk(&w, 1, false, 0, t0 + 10000).tripped);
    CHECK_INT(w.count, 3);
    CHECK_INT(w.start_ms, t0);
    CHECK(brk(&w, 1, false, 0, t0 + 20000).tripped);

    /* Past the window across the wrap: a fresh window, no trip. */
    w = (duneos_breaker_window_t){ 0 };
    for (uint32_t i = 0; i < 3; i++)
        brk(&w, 1, false, 0, t0 + i * 1000);
    CHECK(!brk(&w, 1, false, 0, t0 + BRK_WINDOW + 1).tripped);
    CHECK_INT(w.count, 1);
}

static void test_exit_log_level(void)
{
    /* A command that ends is routine, whatever its code, and so is a stop. */
    for (int code = 0; code < 125; code++)
        CHECK_INT(duneos_supervisor_exit_log_level(true, code, false, false), DUNEOS_EXIT_LOG_DEBUG);
    CHECK_INT(duneos_supervisor_exit_log_level(true, 130, false, false), DUNEOS_EXIT_LOG_DEBUG);
    CHECK_INT(duneos_supervisor_exit_log_level(true, 143, false, false), DUNEOS_EXIT_LOG_DEBUG);
    /* The kernel's own kill codes (WDT, stack overflow, CPU exception) are errors
     * when the kernel ended the task... */
    CHECK_INT(duneos_supervisor_exit_log_level(true, 125, false, true), DUNEOS_EXIT_LOG_ERROR);
    CHECK_INT(duneos_supervisor_exit_log_level(true, 126, false, true), DUNEOS_EXIT_LOG_ERROR);
    CHECK_INT(duneos_supervisor_exit_log_level(true, 127, false, true), DUNEOS_EXIT_LOG_ERROR);
    /* ...and a warning when the child chose them: `sh` relaying "command not found". */
    CHECK_INT(duneos_supervisor_exit_log_level(true, 125, false, false), DUNEOS_EXIT_LOG_WARN);
    CHECK_INT(duneos_supervisor_exit_log_level(true, 126, false, false), DUNEOS_EXIT_LOG_WARN);
    CHECK_INT(duneos_supervisor_exit_log_level(true, 127, false, false), DUNEOS_EXIT_LOG_WARN);
    /* A service that exits is always an error-level line. */
    CHECK_INT(duneos_supervisor_exit_log_level(false, 0, false, false), DUNEOS_EXIT_LOG_INFO);
    CHECK_INT(duneos_supervisor_exit_log_level(false, 0, true, false), DUNEOS_EXIT_LOG_ERROR);
    CHECK_INT(duneos_supervisor_exit_log_level(false, 1, false, false), DUNEOS_EXIT_LOG_ERROR);
    CHECK_INT(duneos_supervisor_exit_log_level(false, 125, false, false), DUNEOS_EXIT_LOG_ERROR);
    CHECK_INT(duneos_supervisor_exit_log_level(false, 127, false, false), DUNEOS_EXIT_LOG_ERROR);
}

static void test_fd_reclaim_log_level(void)
{
    CHECK_INT(duneos_supervisor_fd_reclaim_log_level(true, true, false), DUNEOS_EXIT_LOG_DEBUG);
    CHECK_INT(duneos_supervisor_fd_reclaim_log_level(true, true, true), DUNEOS_EXIT_LOG_WARN);
    CHECK_INT(duneos_supervisor_fd_reclaim_log_level(true, false, false), DUNEOS_EXIT_LOG_WARN);
    CHECK_INT(duneos_supervisor_fd_reclaim_log_level(false, false, false), DUNEOS_EXIT_LOG_WARN);
}

static void test_stop_at_safe_point_exits(void)
{
    CHECK_INT(duneos_supervisor_stop_decide(true, true, 0, DUNEOS_STOP_GRACE_MS),
              DUNEOS_STOP_EXIT);
    /* Even a stop that has waited out the grace period is completed by the
     * task itself when it gets there first. */
    CHECK_INT(duneos_supervisor_stop_decide(true, true, 5000, DUNEOS_STOP_GRACE_MS),
              DUNEOS_STOP_EXIT);
    CHECK_INT(duneos_supervisor_stop_decide(false, true, 0, DUNEOS_STOP_GRACE_MS),
              DUNEOS_STOP_WAIT);
}

static void test_stop_forces_after_grace(void)
{
    CHECK_INT(duneos_supervisor_stop_decide(true, false, 0, DUNEOS_STOP_GRACE_MS),
              DUNEOS_STOP_WAIT);
    CHECK_INT(duneos_supervisor_stop_decide(true, false, DUNEOS_STOP_GRACE_MS - 1,
                                            DUNEOS_STOP_GRACE_MS), DUNEOS_STOP_WAIT);
    CHECK_INT(duneos_supervisor_stop_decide(true, false, DUNEOS_STOP_GRACE_MS,
                                            DUNEOS_STOP_GRACE_MS), DUNEOS_STOP_FORCE);
    CHECK_INT(duneos_supervisor_stop_decide(false, false, 99999, DUNEOS_STOP_GRACE_MS),
              DUNEOS_STOP_WAIT);
    CHECK(DUNEOS_STOP_GRACE_MS > 150 && DUNEOS_STOP_GRACE_MS < 5000);
}

static void test_stop_never_forced_inside_a_section(void)
{
    CHECK(duneos_supervisor_stop_force_allowed(false, 0));
    CHECK(!duneos_supervisor_stop_force_allowed(true, DUNEOS_STOP_GRACE_MS));
    CHECK(!duneos_supervisor_stop_force_allowed(true, DUNEOS_STOP_DEFER_MAX_MS - 1));
    CHECK(!duneos_supervisor_stop_force_allowed(true, DUNEOS_STOP_DEFER_MAX_MS));
    CHECK(!duneos_supervisor_stop_force_allowed(true, UINT32_MAX));

    CHECK_INT(duneos_supervisor_force_verdict(false, 0), DUNEOS_FORCE_DELETE);
    CHECK_INT(duneos_supervisor_force_verdict(false, UINT32_MAX), DUNEOS_FORCE_DELETE);
    CHECK_INT(duneos_supervisor_force_verdict(true, 0), DUNEOS_FORCE_REFUSE);
    CHECK_INT(duneos_supervisor_force_verdict(true, DUNEOS_STOP_DEFER_MAX_MS - 1),
              DUNEOS_FORCE_REFUSE);
    CHECK_INT(duneos_supervisor_force_verdict(true, DUNEOS_STOP_DEFER_MAX_MS),
              DUNEOS_FORCE_LIVENESS);
    CHECK_INT(duneos_supervisor_force_verdict(true, UINT32_MAX), DUNEOS_FORCE_LIVENESS);
    /* above a passive survey and a netdev_call (5 s each) */
    CHECK(DUNEOS_STOP_DEFER_MAX_MS > 5000);
}

static void test_the_bound_counts_from_the_last_progress(void)
{
    duneos_stop_state_t st = { .pending = true, .req_ms = 0, .depth = 1, .progress_ms = 0 };
    uint32_t t = DUNEOS_STOP_GRACE_MS;
    CHECK_INT(duneos_stop_state_tick(&st, t), DUNEOS_FORCE_TICK_NONE);
    CHECK(!st.forced);
    CHECK_INT(duneos_stop_state_tick(&st, DUNEOS_STOP_DEFER_MAX_MS), DUNEOS_FORCE_TICK_LIVENESS);

    duneos_stop_state_progress(&st, DUNEOS_STOP_DEFER_MAX_MS - 10);
    CHECK_INT(duneos_stop_state_tick(&st, DUNEOS_STOP_DEFER_MAX_MS), DUNEOS_FORCE_TICK_NONE);
    CHECK_INT(duneos_stop_state_tick(&st, DUNEOS_STOP_DEFER_MAX_MS - 10 + DUNEOS_STOP_DEFER_MAX_MS),
              DUNEOS_FORCE_TICK_LIVENESS);

    duneos_stop_state_leave(&st, 40000);
    CHECK(st.depth == 0);
    CHECK_INT(duneos_stop_state_tick(&st, 40001), DUNEOS_FORCE_TICK_POST);
    CHECK(st.forced);
}

static void test_the_watchdog_obeys_the_same_rule(void)
{
    CHECK(duneos_supervisor_force_is_gated(0));
    CHECK(duneos_supervisor_force_is_gated(125));
    CHECK(!duneos_supervisor_force_is_gated(126));
    CHECK(!duneos_supervisor_force_is_gated(127));
    CHECK(!duneos_supervisor_stop_force_allowed(true, DUNEOS_STOP_DEFER_MAX_MS));
}

static void test_a_nested_section_end_is_not_a_safe_point(void)
{
    duneos_stop_state_t st = { .pending = true };
    duneos_stop_state_enter(&st, 10);
    duneos_stop_state_enter(&st, 11);
    CHECK(!duneos_stop_state_leave(&st, 12));
    CHECK_INT(st.depth, 1);
    CHECK(duneos_stop_state_leave(&st, 13));
    CHECK_INT(st.depth, 0);
    CHECK(duneos_stop_state_leave(&st, 14));
}

static void test_the_bound_never_predates_the_request(void)
{
    duneos_stop_state_t st = { .pending = true, .req_ms = 100000, .depth = 1, .progress_ms = 1000 };
    uint32_t t = 100000 + DUNEOS_STOP_GRACE_MS;
    CHECK_INT(duneos_stop_state_tick(&st, t), DUNEOS_FORCE_TICK_NONE);
    CHECK_INT(duneos_stop_state_tick(&st, 100000 + DUNEOS_STOP_DEFER_MAX_MS - 1),
              DUNEOS_FORCE_TICK_NONE);
    CHECK_INT(duneos_stop_state_tick(&st, 100000 + DUNEOS_STOP_DEFER_MAX_MS),
              DUNEOS_FORCE_TICK_LIVENESS);
}

static void test_the_watchdog_verdict_obeys_the_section_rule(void)
{
    CHECK_INT(duneos_supervisor_wdt_verdict(true, false, 0), DUNEOS_FORCE_DELETE);
    CHECK_INT(duneos_supervisor_wdt_verdict(true, true, 0), DUNEOS_FORCE_REFUSE);
    CHECK_INT(duneos_supervisor_wdt_verdict(true, true, DUNEOS_STOP_DEFER_MAX_MS - 1),
              DUNEOS_FORCE_REFUSE);
    CHECK_INT(duneos_supervisor_wdt_verdict(true, true, DUNEOS_STOP_DEFER_MAX_MS),
              DUNEOS_FORCE_LIVENESS);
    CHECK_INT(duneos_supervisor_wdt_verdict(false, true, UINT32_MAX), DUNEOS_FORCE_REFUSE);
}

static void test_a_section_entered_after_the_decision_is_not_deleted(void)
{
    duneos_stop_state_t st = { .pending = true, .req_ms = 0 };
    CHECK_INT(duneos_stop_state_tick(&st, DUNEOS_STOP_GRACE_MS), DUNEOS_FORCE_TICK_POST);
    CHECK(st.forced);
    duneos_stop_state_posted(&st, true);

    duneos_stop_state_enter(&st, DUNEOS_STOP_GRACE_MS + 1);
    CHECK(!duneos_stop_state_commit(&st));
    CHECK(!st.forced);
    CHECK(st.pending);

    CHECK_INT(duneos_stop_state_tick(&st, DUNEOS_STOP_GRACE_MS + 100), DUNEOS_FORCE_TICK_NONE);

    duneos_stop_state_leave(&st, DUNEOS_STOP_GRACE_MS + 200);
    /* the section's end is a safe point: the task completes the stop itself */
    CHECK_INT(duneos_supervisor_stop_decide(st.pending, true, DUNEOS_STOP_GRACE_MS + 200,
                                            DUNEOS_STOP_GRACE_MS), DUNEOS_STOP_EXIT);
}

static void test_a_refused_post_is_retried_on_the_next_tick(void)
{
    duneos_stop_state_t st = { .pending = true, .req_ms = 0 };
    CHECK_INT(duneos_stop_state_tick(&st, DUNEOS_STOP_GRACE_MS), DUNEOS_FORCE_TICK_POST);
    duneos_stop_state_posted(&st, false);
    CHECK(!st.forced);
    CHECK_INT(duneos_stop_state_tick(&st, DUNEOS_STOP_GRACE_MS + 50), DUNEOS_FORCE_TICK_POST);
    duneos_stop_state_posted(&st, true);
    CHECK_INT(duneos_stop_state_tick(&st, DUNEOS_STOP_GRACE_MS + 100), DUNEOS_FORCE_TICK_NONE);
    CHECK(duneos_stop_state_commit(&st));
}

/* A watchdog post the full queue refused takes the slot out of `crashed`, so the next check
 * fires the watchdog again: a slot left marked with its code 125 lost is never killed. */
static void test_a_refused_watchdog_post_is_retried(void)
{
    bool crashed = false;
    CHECK(duneos_supervisor_wdt_fires(true, true, crashed, 100, 0, 150));
    crashed = true;                              /* marked at the decision, as the timer does */
    CHECK(!duneos_supervisor_wdt_fires(true, true, crashed, 100, 0, 200));
    duneos_wdt_posted(&crashed, false);
    CHECK(!crashed);
    CHECK(duneos_supervisor_wdt_fires(true, true, crashed, 100, 0, 250));
    crashed = true;
    duneos_wdt_posted(&crashed, true);
    CHECK(crashed);
}

/* A wait inside a section ends once the grace of a stop is over, delivered or not, and
 * never before the request or without one. */
static void test_a_wait_in_a_section_ends_when_the_grace_is_over(void)
{
    duneos_stop_state_t st = { .pending = false, .req_ms = 0 };
    CHECK(!duneos_stop_state_overdue(&st, 5 * DUNEOS_STOP_GRACE_MS));
    st.pending = true;
    st.req_ms = 1000;
    CHECK(!duneos_stop_state_overdue(&st, 1000 + DUNEOS_STOP_GRACE_MS - 1));
    CHECK(duneos_stop_state_overdue(&st, 1000 + DUNEOS_STOP_GRACE_MS));
    st.req_ms = UINT32_MAX - 10;                 /* the clock wraps inside the grace */
    CHECK(!duneos_stop_state_overdue(&st, 100));
    CHECK(duneos_stop_state_overdue(&st, DUNEOS_STOP_GRACE_MS));
}

static void test_fault_exits_stay_immediate(void)
{
    CHECK(duneos_supervisor_exit_is_immediate(125));   /* app WDT */
    CHECK(duneos_supervisor_exit_is_immediate(126));   /* stack overflow */
    CHECK(duneos_supervisor_exit_is_immediate(127));   /* CPU exception */
    CHECK(!duneos_supervisor_exit_is_immediate(0));
    CHECK(!duneos_supervisor_exit_is_immediate(130));
    CHECK(!duneos_supervisor_exit_is_immediate(143));
}

static void test_stop_code_preserved(void)
{
    CHECK_INT(duneos_supervisor_stop_code(false), 143);
    CHECK_INT(duneos_supervisor_stop_code(true), 130);
}

/* The supervisor's loop with the launch result injected: `res` holds the result of
 * each successive attempt (0 = it loaded). Returns the steps run, in order. */
#define MAXSTEPS 8
typedef struct {
    duneos_recover_step_t steps[MAXSTEPS];
    int                   n;
    bool                  loaded;
} ladder_t;

static ladder_t run_ladder(bool have_home, bool caller_is_home, const int *res, int nres)
{
    ladder_t l = { .n = 0, .loaded = false };
    duneos_recover_t r;
    duneos_recover_start(&r, have_home, caller_is_home);
    while (r.step != DUNEOS_RECOVER_GIVE_UP && l.n < MAXSTEPS) {
        int err = l.n < nres ? res[l.n] : -EIO;
        l.steps[l.n++] = r.step;
        if (err == 0) { l.loaded = true; return l; }
        duneos_recover_after(&r, err);
    }
    return l;
}

#define S_CALLER DUNEOS_RECOVER_CALLER
#define S_AGAIN  DUNEOS_RECOVER_CALLER_AGAIN
#define S_HOME   DUNEOS_RECOVER_HOME
#define S_FALL   DUNEOS_RECOVER_FALLBACK

static void test_recover_caller_returns(void)
{
    const int res[] = { 0 };
    ladder_t l = run_ladder(true, false, res, 1);
    CHECK(l.loaded);
    CHECK_INT(l.n, 1);
    CHECK_INT(l.steps[0], S_CALLER);
}

static void test_recover_enomem_then_success(void)
{
    const int res[] = { -ENOMEM, 0 };
    ladder_t l = run_ladder(true, false, res, 2);
    CHECK(l.loaded);
    CHECK_INT(l.n, 2);
    CHECK_INT(l.steps[1], S_AGAIN);
}

static void test_recover_caller_fails_twice_then_home(void)
{
    const int res[] = { -ENOMEM, -ENOMEM, 0 };
    ladder_t l = run_ladder(true, false, res, 3);
    CHECK(l.loaded);
    CHECK_INT(l.n, 3);
    CHECK_INT(l.steps[2], S_HOME);
}

static void test_recover_other_error_skips_the_second_try(void)
{
    const int res[] = { -ENOENT, 0 };
    ladder_t l = run_ladder(true, false, res, 2);
    CHECK(l.loaded);
    CHECK_INT(l.steps[1], S_HOME);
}

static void test_recover_home_fails_then_fallback(void)
{
    const int res[] = { -ENOENT, -ENOENT, 0 };
    ladder_t l = run_ladder(true, false, res, 3);
    CHECK(l.loaded);
    CHECK_INT(l.n, 3);
    CHECK_INT(l.steps[2], S_FALL);
}

static void test_recover_all_fail_gives_up(void)
{
    const int res[] = { -ENOMEM, -ENOMEM, -ENOENT, -ENOENT };
    ladder_t l = run_ladder(true, false, res, 4);
    CHECK(!l.loaded);
    CHECK_INT(l.n, 4);
    CHECK_INT(l.steps[0], S_CALLER);
    CHECK_INT(l.steps[1], S_AGAIN);
    CHECK_INT(l.steps[2], S_HOME);
    CHECK_INT(l.steps[3], S_FALL);
}

static void test_recover_the_caller_is_home_is_not_tried_twice(void)
{
    const int res[] = { -ENOENT, 0 };
    ladder_t l = run_ladder(true, true, res, 2);
    CHECK(l.loaded);
    CHECK_INT(l.n, 2);
    CHECK_INT(l.steps[0], S_CALLER);
    CHECK_INT(l.steps[1], S_FALL);
}

static void test_recover_no_home_goes_to_the_fallback(void)
{
    const int res[] = { -ENOENT, 0 };
    ladder_t l = run_ladder(false, false, res, 2);
    CHECK(l.loaded);
    CHECK_INT(l.steps[1], S_FALL);
}

static void test_recover_limbo_restarts_after_ten_seconds(void)
{
    CHECK(!duneos_recover_limbo_expired(1000, 10999, false));
    CHECK(duneos_recover_limbo_expired(1000, 11000, false));
    CHECK(!duneos_recover_limbo_expired(1000, 60000, true));
    CHECK(duneos_recover_limbo_expired(0xFFFFFF00u, 0x00002800u, false));
}

static void test_recover_a_daemon_is_not_a_foreground_app(void)
{
    CHECK(duneos_recover_slot_is_foreground(true, DUNEOS_PERM_FB | DUNEOS_PERM_INPUT, true));
    CHECK(!duneos_recover_slot_is_foreground(true, DUNEOS_PERM_NET | DUNEOS_PERM_NET_ADMIN, true));
    CHECK(!duneos_recover_slot_is_foreground(false, DUNEOS_PERM_FB, true));
    CHECK(!duneos_recover_slot_is_foreground(true, 0x3fff, false));
    CHECK(!duneos_recover_slot_is_foreground(true, DUNEOS_PERM_NET, true));
}

static void test_recover_display_node_of_each_kind_of_board(void)
{
    /* PSRAM board: the kernel's panel; no spidev display node. */
    CHECK(duneos_recover_is_display_node("/dev/fb0", NULL));
    CHECK(!duneos_recover_is_display_node("/dev/spidev1.0", NULL));
    CHECK(!duneos_recover_is_display_node("/sys/class/backlight/backlight0/brightness", NULL));
    CHECK(!duneos_recover_is_display_node("/dev/fb", NULL));
    CHECK(!duneos_recover_is_display_node("/dev/fbx", NULL));
    CHECK(!duneos_recover_is_display_node("/dev/shot0", NULL));
    CHECK(!duneos_recover_is_display_node(NULL, NULL));
    /* No-PSRAM board: libdisp over its own spidev node, named by the board. */
    CHECK(duneos_recover_is_display_node("/dev/spidev1.0", "spidev1.0"));
    CHECK(!duneos_recover_is_display_node("/dev/spidev1.1", "spidev1.0"));
    CHECK(!duneos_recover_is_display_node("/dev/spidev1.00", "spidev1.0"));
    CHECK(!duneos_recover_is_display_node("/dev/gpiochip0", "spidev1.0"));
    CHECK(!duneos_recover_is_display_node("/tmp/x", "spidev1.0"));
}

static void test_recover_a_failing_fallback_screen_is_not_a_dismissal(void)
{
    CHECK(duneos_recover_screen_dismissed(0));
    CHECK(!duneos_recover_screen_dismissed(10));
    CHECK(!duneos_recover_screen_dismissed(127));
    CHECK(!duneos_recover_screen_dismissed(143));
}

static void test_recover_a_stop_still_cancels_the_handoff(void)
{
    CHECK_INT(duneos_supervisor_exit_action(DUNEOS_RESTART_ALWAYS, 0, true, false, true),
              DUNEOS_EXIT_ACTION_STOPPED);
    CHECK_INT(duneos_supervisor_exit_action(DUNEOS_RESTART_ALWAYS, 0, false, false, true),
              DUNEOS_EXIT_ACTION_HANDOFF);
}

int main(void)
{
    test_recover_caller_returns();
    test_recover_enomem_then_success();
    test_recover_caller_fails_twice_then_home();
    test_recover_other_error_skips_the_second_try();
    test_recover_home_fails_then_fallback();
    test_recover_all_fail_gives_up();
    test_recover_the_caller_is_home_is_not_tried_twice();
    test_recover_no_home_goes_to_the_fallback();
    test_recover_limbo_restarts_after_ten_seconds();
    test_recover_a_daemon_is_not_a_foreground_app();
    test_recover_display_node_of_each_kind_of_board();
    test_recover_a_failing_fallback_screen_is_not_a_dismissal();
    test_recover_a_stop_still_cancels_the_handoff();
    test_exit_log_level();
    test_fd_reclaim_log_level();
    test_matrix();
    test_named_cases();
    test_target_check();
    test_exit_generation();
    test_wdt_fires();
    test_breaker_user_exit();
    test_breaker_user_restart();
    test_breaker_crash_loop();
    test_breaker_instant_clean_exit();
    test_breaker_uncounted_keeps_window();
    test_breaker_clock_wrap();
    test_stop_at_safe_point_exits();
    test_stop_forces_after_grace();
    test_stop_never_forced_inside_a_section();
    test_the_bound_counts_from_the_last_progress();
    test_the_watchdog_obeys_the_same_rule();
    test_a_section_entered_after_the_decision_is_not_deleted();
    test_a_refused_post_is_retried_on_the_next_tick();
    test_a_refused_watchdog_post_is_retried();
    test_a_wait_in_a_section_ends_when_the_grace_is_over();
    test_a_nested_section_end_is_not_a_safe_point();
    test_the_bound_never_predates_the_request();
    test_the_watchdog_verdict_obeys_the_section_rule();
    test_fault_exits_stay_immediate();
    test_stop_code_preserved();
    return t_report("test_svc_policy");
}
