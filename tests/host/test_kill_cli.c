/*
 * tests/host/test_kill_cli.c — the `kill` bin's argument rules, messages and exit status,
 * compiled from the shipped apps/system/bin/kill/kill_cli.c.
 */

#include <errno.h>
#include <stdio.h>
#include <string.h>

#include "kill_cli.h"
#include "tassert.h"

#define MAX_LINES 8
#define MAX_CALLS 8

static char g_lines[MAX_LINES][200];
static int  g_iserr[MAX_LINES];
static int  g_nlines;
static int  g_pids[MAX_CALLS], g_sigs[MAX_CALLS], g_ncalls;
static int  g_rc;

static void say(const char *line, int is_error, void *ctx)
{
    (void)ctx;
    if (g_nlines < MAX_LINES) {
        g_iserr[g_nlines] = is_error;
        snprintf(g_lines[g_nlines++], sizeof g_lines[0], "%s", line);
    }
}

static int signal_fn(int pid, int sig)
{
    if (g_ncalls < MAX_CALLS) {
        g_pids[g_ncalls] = pid;
        g_sigs[g_ncalls] = sig;
    }
    g_ncalls++;
    return g_rc;
}

static int run(int argc, ...)
{
    char *argv[8] = { (char *)"kill" };
    __builtin_va_list ap;
    __builtin_va_start(ap, argc);
    for (int i = 1; i < argc; i++) argv[i] = __builtin_va_arg(ap, char *);
    __builtin_va_end(ap);
    g_nlines = 0;
    g_ncalls = 0;
    g_rc = 0;
    return kill_cli_run(argc, argv, signal_fn, say, NULL);
}

static void test_default_is_term(void)
{
    CHECK_INT(run(2, "12"), KILL_EXIT_OK);
    CHECK_INT(g_ncalls, 1);
    CHECK_INT(g_pids[0], 12);
    CHECK_INT(g_sigs[0], KILL_SIGTERM);
    CHECK_INT(g_nlines, 0);
}

static void test_the_signal_spellings(void)
{
    CHECK_INT(run(3, "-9", "12"), KILL_EXIT_OK);
    CHECK_INT(g_sigs[0], 9);
    CHECK_INT(g_pids[0], 12);

    CHECK_INT(run(4, "-s", "KILL", "12"), KILL_EXIT_OK);
    CHECK_INT(g_sigs[0], 9);

    CHECK_INT(run(3, "-KILL", "12"), KILL_EXIT_OK);
    CHECK_INT(g_sigs[0], 9);

    CHECK_INT(run(3, "-SIGKILL", "12"), KILL_EXIT_OK);
    CHECK_INT(g_sigs[0], 9);

    CHECK_INT(run(4, "-n", "2", "12"), KILL_EXIT_OK);
    CHECK_INT(g_sigs[0], 2);

    CHECK_INT(run(4, "-s", "INT", "12"), KILL_EXIT_OK);
    CHECK_INT(g_sigs[0], KILL_SIGINT);

    CHECK_INT(run(3, "-0", "12"), KILL_EXIT_OK);
    CHECK_INT(g_sigs[0], 0);

    CHECK_INT(run(4, "--", "12", "13"), KILL_EXIT_OK);
    CHECK_INT(g_ncalls, 2);
    CHECK_INT(g_sigs[0], KILL_SIGTERM);
}

static void test_an_unsupported_signal_is_refused_before_any_pid(void)
{
    CHECK_INT(run(3, "-HUP", "12"), KILL_EXIT_FAIL);
    CHECK_INT(g_ncalls, 0);
    CHECK_INT(g_nlines, 1);
    CHECK_STR(g_lines[0], "kill: unsupported signal 'HUP'");
    CHECK_INT(g_iserr[0], 1);

    CHECK_INT(run(4, "-s", "USR1", "12"), KILL_EXIT_FAIL);
    CHECK(strstr(g_lines[0], "unsupported signal 'USR1'") != NULL);

    CHECK_INT(run(3, "-1", "12"), KILL_EXIT_FAIL);
    CHECK_INT(g_ncalls, 0);
}

static void test_a_name_is_a_bad_pid_with_a_hint(void)
{
    CHECK_INT(run(2, "foo"), KILL_EXIT_FAIL);
    CHECK_INT(g_ncalls, 0);
    CHECK_INT(g_nlines, 2);
    CHECK_STR(g_lines[0], "kill: bad pid 'foo'");
    CHECK(strstr(g_lines[1], "killall") != NULL);
    CHECK_INT(g_iserr[0] & g_iserr[1], 1);

    CHECK_INT(run(3, "foo", "7"), KILL_EXIT_FAIL);
    CHECK_INT(g_ncalls, 1);
    CHECK_INT(g_pids[0], 7);
}

static void test_list(void)
{
    CHECK_INT(run(2, "-l"), KILL_EXIT_OK);
    CHECK_INT(g_nlines, 1);
    CHECK(strstr(g_lines[0], "INT") != NULL);
    CHECK(strstr(g_lines[0], "KILL") != NULL);
    CHECK(strstr(g_lines[0], "TERM") != NULL);
    CHECK_INT(g_iserr[0], 0);
    CHECK_INT(g_ncalls, 0);

    CHECK_INT(run(3, "-l", "9"), KILL_EXIT_OK);
    CHECK_STR(g_lines[0], "KILL");
    CHECK_INT(run(3, "-l", "TERM"), KILL_EXIT_OK);
    CHECK_STR(g_lines[0], "15");
    CHECK_INT(run(3, "-l", "143"), KILL_EXIT_OK);
    CHECK_STR(g_lines[0], "TERM");
    CHECK_INT(run(3, "-l", "HUP"), KILL_EXIT_FAIL);
}

static void test_each_return_value(void)
{
    static const struct { int rc; const char *line; } t[] = {
        { -ESRCH,  "kill: (12) - No such process" },
        { -EBUSY,  "kill: (12) - Operation not permitted" },
        { -EAGAIN, "kill: (12) - still starting, try again" },
        { -EINVAL, "kill: (12) - failed (-22)" },
    };
    for (unsigned i = 0; i < sizeof t / sizeof t[0]; i++) {
        char *argv[] = { (char *)"kill", (char *)"12" };
        g_nlines = 0;
        g_ncalls = 0;
        g_rc = t[i].rc;
        CHECK_INT(kill_cli_run(2, argv, signal_fn, say, NULL), KILL_EXIT_FAIL);
        CHECK_INT(g_nlines, 1);
        CHECK_STR(g_lines[0], t[i].line);
        CHECK_INT(g_iserr[0], 1);
    }
}

static void test_usage_and_no_arguments(void)
{
    CHECK_INT(run(1), KILL_EXIT_FAIL);
    CHECK_STR(g_lines[0], KILL_CLI_USAGE);

    CHECK_INT(run(2, "-9"), KILL_EXIT_FAIL);
    CHECK_STR(g_lines[0], KILL_CLI_USAGE);
    CHECK_INT(g_ncalls, 0);

    char *argv[] = { NULL };
    g_nlines = 0;
    CHECK_INT(kill_cli_run(0, argv, signal_fn, say, NULL), KILL_EXIT_FAIL);
    CHECK(strstr(g_lines[0], "no arguments received") != NULL);
}

static void test_several_pids_keep_going_after_a_failure(void)
{
    char *argv[] = { (char *)"kill", (char *)"3", (char *)"4" };
    g_nlines = 0;
    g_ncalls = 0;
    g_rc = -ESRCH;
    CHECK_INT(kill_cli_run(3, argv, signal_fn, say, NULL), KILL_EXIT_FAIL);
    CHECK_INT(g_ncalls, 2);
    CHECK_INT(g_nlines, 2);
}

int main(void)
{
    test_default_is_term();
    test_the_signal_spellings();
    test_an_unsupported_signal_is_refused_before_any_pid();
    test_a_name_is_a_bad_pid_with_a_hint();
    test_list();
    test_each_return_value();
    test_usage_and_no_arguments();
    test_several_pids_keep_going_after_a_failure();
    return t_report("test_kill_cli");
}
