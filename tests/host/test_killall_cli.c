/*
 * tests/host/test_killall_cli.c — `killall`'s matching by name, from the shipped
 * apps/system/bin/kill/kill_cli.c.
 */

#include <errno.h>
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

static int list(kill_proc_t *out, int max)
{
    static const struct { int pid; const char *name; } t[] = {
        { 2, "usb_shell" }, { 5, "a" }, { 6, "b" }, { 9, "a" }, { 12, "wifi_daemon" },
    };
    int n = 0;
    for (unsigned i = 0; i < sizeof t / sizeof t[0] && n < max; i++, n++) {
        out[n].pid = t[i].pid;
        snprintf(out[n].name, sizeof out[n].name, "%s", t[i].name);
    }
    return n;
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
    return killall_cli_run(argc, argv, list, signal_fn, say, NULL);
}

static void test_every_instance_of_every_name_gets_term(void)
{
    CHECK_INT(run(3, "a", "b"), KILL_EXIT_OK);
    CHECK_INT(g_ncalls, 3);
    CHECK_INT(g_pids[0], 5);
    CHECK_INT(g_pids[1], 9);
    CHECK_INT(g_pids[2], 6);
    for (int i = 0; i < 3; i++) CHECK_INT(g_sigs[i], KILL_SIGTERM);
    CHECK_INT(g_nlines, 0);
}

static void test_no_match_is_status_1(void)
{
    CHECK_INT(run(2, "nosuch"), KILL_EXIT_FAIL);
    CHECK_INT(g_ncalls, 0);
    CHECK_STR(g_lines[0], "killall: nosuch: no process killed");

    CHECK_INT(run(3, "a", "nosuch"), KILL_EXIT_FAIL);
    CHECK_INT(g_ncalls, 2);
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
    CHECK_INT(killall_cli_run(2, argv, list, signal_fn, say, NULL), KILL_EXIT_FAIL);
    CHECK_INT(g_ncalls, 2);
    CHECK_STR(g_lines[0], "killall: (5) - Operation not permitted");

    CHECK_INT(run(1), KILL_EXIT_FAIL);
    CHECK_STR(g_lines[0], KILLALL_CLI_USAGE);
    CHECK_INT(run(2, "-9"), KILL_EXIT_FAIL);
}

int main(void)
{
    test_every_instance_of_every_name_gets_term();
    test_no_match_is_status_1();
    test_the_signal_option();
    test_a_refused_signal_and_usage();
    return t_report("test_killall_cli");
}
