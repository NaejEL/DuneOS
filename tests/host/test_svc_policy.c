/*
 * kernel/duneos_kernel/src/supervisor_policy.c — the restart-after-exit
 * decision (SVC-01), compiled from the shipped source.
 */

#include <errno.h>
#include <stdint.h>

#include "duneos/supervisor_policy.h"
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

int main(void)
{
    test_matrix();
    test_named_cases();
    test_target_check();
    test_exit_generation();
    test_wdt_fires();
    return t_report("test_svc_policy");
}
