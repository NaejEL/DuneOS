/*
 * tests/host/test_kill_cli.c — PROC-01: the `kill` bin's messages, exit status and
 * multi-name handling, compiled from the shipped apps/system/bin/kill/kill_cli.c.
 */

#include <errno.h>
#include <stdio.h>
#include <string.h>

#include "kill_cli.h"
#include "tassert.h"

#define MAX_LINES 8

static char g_lines[MAX_LINES][200];
static int  g_nlines;
static const char *g_called[4];
static int  g_ncalled;
static int  g_rc[4];

static int g_iserr[MAX_LINES];

static void say(const char *line, int is_error, void *ctx)
{
    (void)ctx;
    if (g_nlines < MAX_LINES) {
        g_iserr[g_nlines] = is_error;
        snprintf(g_lines[g_nlines++], sizeof g_lines[0], "%s", line);
    }
}

static int stop(const char *name)
{
    int rc = g_ncalled < 4 ? g_rc[g_ncalled] : 0;
    if (g_ncalled < 4) g_called[g_ncalled] = name;
    g_ncalled++;
    return rc;
}

static void reset(int rc0, int rc1)
{
    g_nlines = 0;
    g_ncalled = 0;
    g_rc[0] = rc0;
    g_rc[1] = rc1;
}

static int run(int argc, char **argv)
{
    return kill_cli_run(argc, argv, stop, say, NULL);
}

static void test_each_return_value(void)
{
    static const struct { int rc; const char *line; } t[] = {
        { 0,        "kill: 'x' stopped (start x relaunches it)" },
        { -ENOENT,  "kill: no running app 'x' (see ps)" },
        { -EBUSY,   "kill: 'x' is this shell" },
        { -EAGAIN,  "kill: 'x' is still starting, try again" },
        { -EINVAL,  "kill: 'x' failed (-22)" },
    };
    for (unsigned i = 0; i < sizeof t / sizeof t[0]; i++) {
        char *argv[] = { (char *)"kill", (char *)"x" };
        reset(t[i].rc, 0);
        CHECK_INT(run(2, argv), t[i].rc == 0 ? KILL_EXIT_OK : KILL_EXIT_FAIL);
        CHECK_INT(g_nlines, 1);
        CHECK_STR(g_lines[0], t[i].line);
        CHECK_INT(g_iserr[0], t[i].rc != 0);
        CHECK_INT(g_ncalled, 1);
    }
}

static void test_no_argument(void)
{
    char *argv[] = { (char *)"kill" };
    reset(0, 0);
    CHECK_INT(run(1, argv), KILL_EXIT_FAIL);
    CHECK_INT(g_nlines, 1);
    CHECK_STR(g_lines[0], "usage: kill <name>...");
    CHECK_INT(g_ncalled, 0);
}

static void test_no_arguments_received(void)
{
    char *argv[] = { NULL };
    reset(0, 0);
    CHECK_INT(run(0, argv), KILL_EXIT_FAIL);
    CHECK_INT(g_nlines, 1);
    CHECK_STR(g_lines[0], "kill: no arguments received — command not run");
    CHECK_INT(g_ncalled, 0);
}

static void test_signal_option_is_refused_before_any_name(void)
{
    char *argv[] = { (char *)"kill", (char *)"a", (char *)"-9" };
    reset(0, 0);
    CHECK_INT(run(3, argv), KILL_EXIT_FAIL);
    CHECK_INT(g_nlines, 2);
    CHECK_STR(g_lines[0], "kill: signals are not supported");
    CHECK_STR(g_lines[1], "usage: kill <name>...");
    CHECK_INT(g_ncalled, 0);
}

static void test_several_names_in_order(void)
{
    char *argv[] = { (char *)"kill", (char *)"a", (char *)"b" };
    reset(-ENOENT, 0);
    CHECK_INT(run(3, argv), KILL_EXIT_FAIL);
    CHECK_INT(g_ncalled, 2);
    CHECK_STR(g_called[0], "a");
    CHECK_STR(g_called[1], "b");
    CHECK_INT(g_nlines, 2);
    CHECK_STR(g_lines[0], "kill: no running app 'a' (see ps)");
    CHECK_STR(g_lines[1], "kill: 'b' stopped (start b relaunches it)");

    reset(0, 0);
    CHECK_INT(run(3, argv), KILL_EXIT_OK);
    CHECK_INT(g_ncalled, 2);
}

int main(void)
{
    test_each_return_value();
    test_no_argument();
    test_no_arguments_received();
    test_signal_option_is_refused_before_any_name();
    test_several_names_in_order();
    return t_report("test_kill_cli");
}
