/*
 * tests/host/test_killall_cli.c — `killall`'s matching by name, from the shipped
 * apps/system/bin/kill/kill_cli.c.
 */

#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <string.h>

#include "kill_cli.h"
#include "tassert.h"

#define MAX_LINES 8
#define MAX_CALLS 8

static char g_lines[MAX_LINES][200];
static int  g_nlines;
static int  g_pids[MAX_CALLS], g_sigs[MAX_CALLS], g_ncalls;
static int  g_rc;

static void say(const char *line, int is_error, void *ctx)
{
    (void)ctx; (void)is_error;
    if (g_nlines < MAX_LINES) snprintf(g_lines[g_nlines++], sizeof g_lines[0], "%s", line);
}

static const struct { int pid; const char *name; } g_table[] = {
    { 2, "usb_shell" }, { 5, "a" }, { 6, "b" }, { 9, "a" }, { 12, "wifi_daemon" },
};
static int g_listed = -1;

static int each(kill_visit_fn visit, void *ctx)
{
    if (g_listed == -2) return -1;
    for (unsigned i = 0; i < sizeof g_table / sizeof g_table[0]; i++) {
        kill_proc_t p = { .pid = g_table[i].pid };
        snprintf(p.name, sizeof p.name, "%s", g_table[i].name);
        if (visit(&p, ctx) != 0) break;
    }
    return 0;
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
    char *argv[8] = { (char *)"killall" };
    __builtin_va_list ap;
    __builtin_va_start(ap, argc);
    for (int i = 1; i < argc; i++) argv[i] = __builtin_va_arg(ap, char *);
    __builtin_va_end(ap);
    g_nlines = 0;
    g_ncalls = 0;
    g_rc = 0;
    return killall_cli_run(argc, argv, each, 0, signal_fn, say, NULL);
}

static void test_every_instance_of_every_name_gets_term(void)
{
    CHECK_INT(run(3, "a", "b"), KILL_EXIT_OK);
    CHECK_INT(g_ncalls, 3);
    CHECK_INT(g_pids[0], 5);
    CHECK_INT(g_pids[1], 6);
    CHECK_INT(g_pids[2], 9);
    for (int i = 0; i < 3; i++) CHECK_INT(g_sigs[i], KILL_SIGTERM);
    CHECK_INT(g_nlines, 0);
}

static void test_a_pid_is_signalled_once(void)
{
    CHECK_INT(run(4, "a", "a", "b"), KILL_EXIT_OK);
    CHECK_INT(g_ncalls, 3);
    CHECK_INT(g_pids[0], 5);
    CHECK_INT(g_pids[1], 6);
    CHECK_INT(g_pids[2], 9);
}

static void test_the_ceiling_spares_a_restarted_service(void)
{
    char *argv[] = { (char *)"killall", (char *)"a" };
    g_nlines = 0;
    g_ncalls = 0;
    g_rc = 0;
    CHECK_INT(killall_cli_run(2, argv, each, 6, signal_fn, say, NULL), KILL_EXIT_OK);
    CHECK_INT(g_ncalls, 1);
    CHECK_INT(g_pids[0], 5);
}

static const int *g_wrap_pids;
static int g_wrap_n;

static int each_wrap(kill_visit_fn visit, void *ctx)
{
    for (int i = 0; i < g_wrap_n; i++) {
        kill_proc_t p = { .pid = g_wrap_pids[i] };
        snprintf(p.name, sizeof p.name, "a");
        if (visit(&p, ctx) != 0) break;
    }
    return 0;
}

static void test_the_ceiling_survives_the_pid_wrap(void)
{
    char *argv[] = { (char *)"killall", (char *)"a" };

    /* killall born after the counter wrapped: older pids are large, one is small. */
    static const int after[] = { INT_MAX - 5, 2, 3, 4, 9 };
    g_wrap_pids = after; g_wrap_n = 5;
    g_nlines = 0; g_ncalls = 0; g_rc = 0;
    CHECK_INT(killall_cli_run(2, argv, each_wrap, 3, signal_fn, say, NULL), KILL_EXIT_OK);
    CHECK_INT(g_ncalls, 3);
    CHECK_INT(g_pids[0], INT_MAX - 5);
    CHECK_INT(g_pids[1], 2);
    CHECK_INT(g_pids[2], 3);

    /* killall born just before the wrap: a service restarted past it has a small pid. */
    static const int before[] = { INT_MAX - 10, INT_MAX - 1, 2, 3 };
    g_wrap_pids = before; g_wrap_n = 4;
    g_nlines = 0; g_ncalls = 0; g_rc = 0;
    CHECK_INT(killall_cli_run(2, argv, each_wrap, INT_MAX - 1, signal_fn, say, NULL),
              KILL_EXIT_OK);
    CHECK_INT(g_ncalls, 2);
    CHECK_INT(g_pids[0], INT_MAX - 10);
    CHECK_INT(g_pids[1], INT_MAX - 1);

    CHECK(killall_pid_is_newer(7, 6));
    CHECK(!killall_pid_is_newer(6, 6));
    CHECK(!killall_pid_is_newer(5, 6));
    CHECK(killall_pid_is_newer(2, INT_MAX));
    CHECK(!killall_pid_is_newer(INT_MAX, 2));
}

static void test_no_cap_on_names_or_apps_but_a_said_one(void)
{
    char *many[KILLALL_MAX_NAMES + 3] = { (char *)"killall" };
    for (int i = 1; i < KILLALL_MAX_NAMES + 3; i++) many[i] = (char *)"a";
    g_nlines = 0;
    g_ncalls = 0;
    CHECK_INT(killall_cli_run(KILLALL_MAX_NAMES + 3, many, each, 0, signal_fn, say, NULL),
              KILL_EXIT_FAIL);
    CHECK_INT(g_ncalls, 0);
    CHECK(strstr(g_lines[0], "too many names") != NULL);

    g_listed = -2;
    CHECK_INT(run(2, "a"), KILL_EXIT_FAIL);
    CHECK_INT(g_ncalls, 0);
    CHECK_STR(g_lines[0], "killall: /proc: cannot list processes");
    g_listed = -1;
}

static void test_no_match_is_status_1(void)
{
    CHECK_INT(run(2, "nosuch"), KILL_EXIT_FAIL);
    CHECK_INT(g_ncalls, 0);
    CHECK_STR(g_lines[0], "killall: nosuch: no process killed");

    CHECK_INT(run(3, "a", "nosuch"), KILL_EXIT_FAIL);
    CHECK_INT(g_ncalls, 2);
    CHECK_STR(g_lines[0], "killall: nosuch: no process killed");
}

static void test_the_signal_option(void)
{
    CHECK_INT(run(3, "-9", "b"), KILL_EXIT_OK);
    CHECK_INT(g_sigs[0], 9);
    CHECK_INT(run(3, "-KILL", "b"), KILL_EXIT_OK);
    CHECK_INT(g_sigs[0], 9);
    CHECK_INT(run(3, "-HUP", "b"), KILL_EXIT_FAIL);
    CHECK_INT(g_ncalls, 0);
    CHECK(strstr(g_lines[0], "unsupported signal 'HUP'") != NULL);
}

static void test_a_refused_signal_and_usage(void)
{
    char *argv[] = { (char *)"killall", (char *)"a" };
    g_nlines = 0;
    g_ncalls = 0;
    g_rc = -EBUSY;
    CHECK_INT(killall_cli_run(2, argv, each, 0, signal_fn, say, NULL), KILL_EXIT_FAIL);
    CHECK_INT(g_ncalls, 2);
    CHECK_STR(g_lines[0], "killall: (5) - Operation not permitted");

    CHECK_INT(run(1), KILL_EXIT_FAIL);
    CHECK_STR(g_lines[0], KILLALL_CLI_USAGE);
    CHECK_INT(run(2, "-9"), KILL_EXIT_FAIL);
}

int main(void)
{
    test_every_instance_of_every_name_gets_term();
    test_a_pid_is_signalled_once();
    test_the_ceiling_spares_a_restarted_service();
    test_the_ceiling_survives_the_pid_wrap();
    test_no_cap_on_names_or_apps_but_a_said_one();
    test_no_match_is_status_1();
    test_the_signal_option();
    test_a_refused_signal_and_usage();
    return t_report("test_killall_cli");
}
