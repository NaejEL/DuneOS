/*
 * POSIX-04 AC7 and AC8 — the signal rules from the shipped sources: libdune's
 * handler table, the kernel's safe-point decision and register check, and the
 * kill() argument checks over the child table. The unit's own names are
 * renamed so they do not replace the host's, and the two kernel entry points it
 * calls are replaced by the same rules the kernel applies.
 */
#include <errno.h>
#include <setjmp.h>
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "duneos/child_table.h"
#include "duneos/posix_signal.h"
#include "duneos/supervisor_policy.h"
#include "tassert.h"

static bool     g_captured;
static int      g_register_calls;
static void   (*g_dispatch)(int);
static uint32_t g_caught, g_ignored;

int duneos_signal_register(void (*dispatch)(int), uint32_t caught, uint32_t ignored)
{
    bool store;
    int rc = duneos_signal_register_check(g_captured, true, dispatch != NULL,
                                          caught, ignored, &store);
    g_register_calls++;
    if (rc == 0 && store) {
        g_dispatch = dispatch;
        g_caught   = caught;
        g_ignored  = ignored;
    }
    return rc;
}

static jmp_buf g_exit;
static int     g_exit_code = -1;

void duneos_exit(int code)
{
    g_exit_code = code;
    longjmp(g_exit, 1);
}

#define signal    dune_signal
#define sigaction(...) dune_sigaction(__VA_ARGS__)
#define raise     dune_raise
#define abort     dune_abort
#include "../../libdune/src/libdune_signal.c"
#undef signal
#undef sigaction
#undef raise
#undef abort

static int g_seen;
static void handler(int sig) { g_seen = sig; }
static void other(int sig)   { g_seen = -sig; }

static void reset(void)
{
    memset(&s_tab, 0, sizeof(s_tab));
    g_captured = false;
    g_dispatch = NULL;
    g_caught = g_ignored = 0;
    g_register_calls = 0;
    g_seen = 0;
    g_exit_code = -1;
}

static void test_uncatchable_and_out_of_range_signals(void)
{
    reset();
    struct sigaction act;
    memset(&act, 0, sizeof(act));
    act.sa_handler = handler;
    errno = 0;
    CHECK_INT(dune_sigaction(SIGKILL, &act, NULL), -1);
    CHECK_INT(errno, EINVAL);
    errno = 0;
    CHECK(dune_signal(SIGKILL, handler) == SIG_ERR);
    CHECK_INT(errno, EINVAL);
    errno = 0;
    CHECK(dune_signal(SIGSTOP, handler) == SIG_ERR);
    CHECK_INT(errno, EINVAL);
    errno = 0;
    CHECK(dune_signal(0, handler) == SIG_ERR);
    CHECK_INT(errno, EINVAL);
    errno = 0;
    CHECK(dune_signal(DUNEOS_NSIG, handler) == SIG_ERR);
    CHECK_INT(errno, EINVAL);
    errno = 0;
    CHECK_INT(dune_sigaction(-3, &act, NULL), -1);
    CHECK_INT(errno, EINVAL);
    CHECK_INT(g_register_calls, 0);
}

static void test_signal_and_sigaction_share_one_table(void)
{
    reset();
    CHECK(dune_signal(SIGTERM, handler) == SIG_DFL);
    struct sigaction old;
    memset(&old, 0, sizeof(old));
    CHECK_INT(dune_sigaction(SIGTERM, NULL, &old), 0);
    CHECK(old.sa_handler == handler);
    CHECK_INT(old.sa_flags, 0);

    struct sigaction act;
    memset(&act, 0, sizeof(act));
    act.sa_handler = other;
    CHECK_INT(dune_sigaction(SIGTERM, &act, &old), 0);
    CHECK(old.sa_handler == handler);
    CHECK(dune_signal(SIGTERM, SIG_IGN) == other);
    CHECK_INT(g_ignored, 1u << SIGTERM);
    CHECK_INT(g_caught, 0);
}

static void test_flags_other_than_resethand_are_refused(void)
{
    reset();
    struct sigaction act;
    memset(&act, 0, sizeof(act));
    act.sa_handler = handler;
    act.sa_flags = SA_RESTART;
    errno = 0;
    CHECK_INT(dune_sigaction(SIGTERM, &act, NULL), -1);
    CHECK_INT(errno, EINVAL);
    act.sa_flags = SA_SIGINFO;
    CHECK_INT(dune_sigaction(SIGTERM, &act, NULL), -1);
    act.sa_flags = SA_RESETHAND;
    CHECK_INT(dune_sigaction(SIGTERM, &act, NULL), 0);
    struct sigaction old;
    CHECK_INT(dune_sigaction(SIGTERM, NULL, &old), 0);
    CHECK((unsigned)old.sa_flags == (unsigned)SA_RESETHAND);
}

static void test_resethand_resets_after_one_delivery(void)
{
    reset();
    struct sigaction act;
    memset(&act, 0, sizeof(act));
    act.sa_handler = handler;
    act.sa_flags = SA_RESETHAND;
    CHECK_INT(dune_sigaction(SIGUSR1, &act, NULL), 0);
    CHECK_INT(g_caught, 1u << SIGUSR1);
    CHECK(g_dispatch != NULL);

    g_dispatch(SIGUSR1);
    CHECK_INT(g_seen, SIGUSR1);
    CHECK_INT(g_caught, 0);
    CHECK(s_tab.handler[SIGUSR1] == SIG_DFL);

    /* The next one meets the default. */
    if (setjmp(g_exit) == 0) dune_raise(SIGUSR1);
    CHECK_INT(g_exit_code, 128 + SIGUSR1);
}

static void test_raise_runs_the_handler_before_it_returns(void)
{
    reset();
    CHECK(dune_signal(SIGUSR1, handler) == SIG_DFL);
    CHECK_INT(dune_raise(SIGUSR1), 0);
    CHECK_INT(g_seen, SIGUSR1);
    CHECK_INT(g_exit_code, -1);
}

static void test_raise_with_the_default_ends_the_app(void)
{
    reset();
    if (setjmp(g_exit) == 0) dune_raise(SIGUSR1);
    CHECK_INT(g_exit_code, 128 + SIGUSR1);

    reset();
    if (setjmp(g_exit) == 0) dune_raise(SIGTERM);
    CHECK_INT(g_exit_code, 143);

    reset();
    if (setjmp(g_exit) == 0) dune_abort();
    CHECK_INT(g_exit_code, 134);
}

static void test_ignored_and_default_ignored_signals_do_nothing(void)
{
    reset();
    dune_signal(SIGUSR1, SIG_IGN);
    CHECK_INT(dune_raise(SIGUSR1), 0);
    CHECK_INT(g_exit_code, -1);
    CHECK_INT(dune_raise(SIGCHLD), 0);
    CHECK_INT(dune_raise(SIGURG), 0);
    CHECK_INT(dune_raise(SIGWINCH), 0);
    CHECK_INT(g_exit_code, -1);
    errno = 0;
    CHECK_INT(dune_raise(0), -1);
    CHECK_INT(errno, EINVAL);
}

static void test_a_handler_install_in_a_captured_run_is_eperm(void)
{
    reset();
    g_captured = true;
    errno = 0;
    CHECK(dune_signal(SIGTERM, handler) == SIG_ERR);
    CHECK_INT(errno, EPERM);
    CHECK(s_tab.handler[SIGTERM] == SIG_DFL);
    /* Ignoring touches no slot: it is accepted and stored nowhere. */
    CHECK(dune_signal(SIGTERM, SIG_IGN) == SIG_DFL);
    CHECK_INT(g_ignored, 0);
    CHECK_INT(dune_raise(SIGTERM), 0);
}

static void test_the_register_rules(void)
{
    bool store;
    CHECK_INT(duneos_signal_register_check(false, true, true, 1u << SIGTERM, 0, &store), 0);
    CHECK(store);
    CHECK_INT(duneos_signal_register_check(false, false, true, 1u << SIGTERM, 0, &store), -EPERM);
    CHECK_INT(duneos_signal_register_check(false, true, true, 1u << SIGKILL, 0, &store), -EINVAL);
    CHECK_INT(duneos_signal_register_check(false, true, true, 0, 1u << SIGSTOP, &store), -EINVAL);
    CHECK_INT(duneos_signal_register_check(false, true, true, 1u, 0, &store), -EINVAL);
    CHECK_INT(duneos_signal_register_check(false, true, true, 1u << SIGINT, 1u << SIGINT, &store), -EINVAL);
    CHECK_INT(duneos_signal_register_check(false, true, false, 1u << SIGINT, 0, &store), -EINVAL);
    CHECK_INT(duneos_signal_register_check(true, true, true, 1u << SIGINT, 0, &store), -EPERM);
}

/* The decision a safe point takes, and the deadline that no outcome moves. */
static void test_a_pending_sigterm_at_a_safe_point(void)
{
    const uint32_t term = 1u << SIGTERM;
    CHECK_INT(duneos_signal_at_safe_point(true, false, SIGTERM, 0, 0, false), DUNEOS_SIGACT_EXIT);
    CHECK_INT(duneos_signal_at_safe_point(true, false, SIGTERM, term, 0, true), DUNEOS_SIGACT_HANDLE);
    CHECK_INT(duneos_signal_at_safe_point(true, false, SIGTERM, 0, term, false), DUNEOS_SIGACT_DISCARD);
    CHECK_INT(duneos_signal_at_safe_point(true, false, SIGTERM, term, 0, false), DUNEOS_SIGACT_EXIT);
    CHECK_INT(duneos_signal_at_safe_point(false, false, SIGTERM, term, 0, true), DUNEOS_SIGACT_NONE);
    CHECK_INT(duneos_signal_at_safe_point(true, true, SIGTERM, term, 0, true), DUNEOS_SIGACT_NONE);

    /* Whatever the table holds, a request pending past the grace is forced. */
    for (int i = 0; i < 3; i++) {
        CHECK_INT(duneos_supervisor_stop_decide(true, false, DUNEOS_STOP_GRACE_MS - 1,
                                                DUNEOS_STOP_GRACE_MS), DUNEOS_STOP_WAIT);
        CHECK_INT(duneos_supervisor_stop_decide(true, false, DUNEOS_STOP_GRACE_MS,
                                                DUNEOS_STOP_GRACE_MS), DUNEOS_STOP_FORCE);
    }
}

static void test_sigkill_ends_the_app_whatever_the_table_holds(void)
{
    const uint32_t all = ~1u;
    CHECK_INT(duneos_signal_at_safe_point(true, false, SIGKILL, all, 0, true), DUNEOS_SIGACT_EXIT);
    CHECK_INT(duneos_signal_at_safe_point(true, false, SIGKILL, 0, all, true), DUNEOS_SIGACT_EXIT);
    CHECK_INT(duneos_signal_at_safe_point(true, false, SIGKILL, 0, 0, false), DUNEOS_SIGACT_EXIT);
    /* ...even after a delivery of an earlier request: the escalation is a new one. */
    CHECK_INT(duneos_signal_at_safe_point(true, false, SIGKILL, 1u << SIGTERM, 0, true), DUNEOS_SIGACT_EXIT);
}

static void test_default_action_codes(void)
{
    CHECK_INT(duneos_sig_exit_code(SIGINT), 130);
    CHECK_INT(duneos_sig_exit_code(SIGTERM), 143);
    CHECK_INT(duneos_sig_exit_code(SIGKILL), 137);
    CHECK_INT(duneos_sig_exit_code(SIGABRT), 134);
    CHECK_INT(duneos_sig_exit_code(SIGUSR1), 128 + SIGUSR1);
    CHECK(duneos_sig_default_ignored(SIGCHLD));
    CHECK(duneos_sig_default_ignored(SIGURG));
    CHECK(duneos_sig_default_ignored(SIGWINCH));
    CHECK(!duneos_sig_default_ignored(SIGTERM));
    CHECK(!duneos_sig_default_ignored(SIGABRT));
    CHECK_INT(DUNEOS_CHILD_EXIT_INTR, duneos_sig_exit_code(SIGINT));
    CHECK_INT(DUNEOS_CHILD_EXIT_TERM, duneos_sig_exit_code(SIGTERM));
    CHECK_INT(DUNEOS_CHILD_EXIT_KILL, duneos_sig_exit_code(SIGKILL));
}

/* AC8 — kill(): only a running child of the caller, only four signals. */
static int p1, p2, s1;
#define PARENT_A ((const void *)&p1)
#define PARENT_B ((const void *)&p2)
#define SLOT1    ((const void *)&s1)

static void test_kill_checks(void)
{
    duneos_child_table_t t;
    duneos_child_table_init(&t);
    int err;
    duneos_child_t *c = duneos_child_reserve(&t, PARENT_A, &err);
    CHECK(c != NULL);
    duneos_child_bind(c, SLOT1, 7);
    const int pid = c->pid;
    const void *slot;
    uint32_t gen;

    CHECK_INT(duneos_child_signal(&t, PARENT_A, pid, 0, &slot, &gen), 0);
    CHECK(slot == NULL);
    CHECK_INT(c->stop_code, 0);

    CHECK_INT(duneos_child_signal(&t, PARENT_A, pid, SIGUSR1, &slot, &gen), -EINVAL);
    CHECK_INT(duneos_child_signal(&t, PARENT_B, pid, 0, &slot, &gen), -ESRCH);
    CHECK_INT(duneos_child_signal(&t, PARENT_A, 0, 0, &slot, &gen), -ESRCH);
    CHECK_INT(duneos_child_signal(&t, PARENT_A, -1, 0, &slot, &gen), -ESRCH);
    CHECK_INT(duneos_child_signal(&t, PARENT_A, pid + 1000, 0, &slot, &gen), -ESRCH);

    CHECK_INT(duneos_child_signal(&t, PARENT_A, pid, SIGTERM, &slot, &gen), 0);
    CHECK(slot == SLOT1);
    CHECK_INT(gen, 7);
    CHECK_INT(c->stop_code, 143);
}

static void test_kill_codes_per_signal(void)
{
    const int sigs[] = { SIGINT, SIGTERM, SIGKILL };
    const int want[] = { 130, 143, 137 };
    for (int i = 0; i < 3; i++) {
        duneos_child_table_t t;
        duneos_child_table_init(&t);
        int err;
        duneos_child_t *c = duneos_child_reserve(&t, PARENT_A, &err);
        duneos_child_bind(c, SLOT1, 1);
        const void *slot;
        uint32_t gen;
        CHECK_INT(duneos_child_signal(&t, PARENT_A, c->pid, sigs[i], &slot, &gen), 0);
        int final;
        void *ext;
        bool release;
        duneos_child_finish(&t, SLOT1, 1, 0, &final, &ext, &release);
        CHECK_INT(final, want[i]);
    }
}

static void test_kill_of_a_reaped_child_is_esrch(void)
{
    duneos_child_table_t t;
    duneos_child_table_init(&t);
    int err;
    duneos_child_t *c = duneos_child_reserve(&t, PARENT_A, &err);
    duneos_child_bind(c, SLOT1, 1);
    const int pid = c->pid;
    int final;
    void *ext;
    bool release;
    duneos_child_finish(&t, SLOT1, 1, 0, &final, &ext, &release);
    const void *slot;
    uint32_t gen;
    CHECK_INT(duneos_child_signal(&t, PARENT_A, pid, 0, &slot, &gen), -ESRCH);
    int code;
    CHECK_INT(duneos_child_take(&t, PARENT_A, pid, &code, &ext), 0);
    CHECK_INT(duneos_child_signal(&t, PARENT_A, pid, 0, &slot, &gen), -ESRCH);
}

int main(void)
{
    test_uncatchable_and_out_of_range_signals();
    test_signal_and_sigaction_share_one_table();
    test_flags_other_than_resethand_are_refused();
    test_resethand_resets_after_one_delivery();
    test_raise_runs_the_handler_before_it_returns();
    test_raise_with_the_default_ends_the_app();
    test_ignored_and_default_ignored_signals_do_nothing();
    test_a_handler_install_in_a_captured_run_is_eperm();
    test_the_register_rules();
    test_a_pending_sigterm_at_a_safe_point();
    test_sigkill_ends_the_app_whatever_the_table_holds();
    test_default_action_codes();
    test_kill_checks();
    test_kill_codes_per_signal();
    test_kill_of_a_reaped_child_is_esrch();
    return t_report("test_posix_signal");
}
