/*
 * kernel/duneos_kernel/src/supervisor_policy.c — the restart-after-exit
 * decision (SVC-01), compiled from the shipped source.
 */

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

int main(void)
{
    test_matrix();
    test_named_cases();
    return t_report("test_svc_policy");
}
