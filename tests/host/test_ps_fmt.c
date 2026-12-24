/*
 * tests/host/test_ps_fmt.c — `ps`'s table and arguments, from the shipped
 * apps/system/bin/ps/ps_fmt.c, plus the /proc status parser both ps and killall use.
 */

#include <stdio.h>
#include <string.h>

#include "proc_list.h"
#include "ps_fmt.h"
#include "tassert.h"

#define MAX_LINES 64

static char g_lines[MAX_LINES][160];
static int  g_iserr[MAX_LINES];
static int  g_n;

static void say(const char *line, int is_error, void *ctx)
{
    (void)ctx;
    if (g_n < MAX_LINES) {
        g_iserr[g_n] = is_error;
        snprintf(g_lines[g_n++], sizeof g_lines[0], "%s", line);
    }
}

static const ps_proc_t PROCS[] = { { 2, "usb_shell" }, { 11, "wifi_daemon" } };

static int g_total = 2;

static int each(ps_visit_fn visit, void *ctx)
{
    if (g_total < 0) return -1;
    for (int i = 0; i < g_total; i++) {
        ps_proc_t p = i < 2 ? PROCS[i] : (ps_proc_t){ 100 + i, "extra" };
        if (visit(&p, ctx) != 0) break;
    }
    return 0;
}

static int run(int argc, char **argv)
{
    g_n = 0;
    return ps_run(argc, argv, each, say, NULL);
}

static void test_default_table(void)
{
    char *argv[] = { (char *)"ps" };
    CHECK_INT(run(1, argv), PS_EXIT_OK);
    CHECK_INT(g_n, 3);
    CHECK_STR(g_lines[0], "  PID USER       TIME COMMAND");
    CHECK_STR(g_lines[1], "    2 root       0:00 usb_shell");
    CHECK_STR(g_lines[2], "   11 root       0:00 wifi_daemon");
    CHECK_INT(g_iserr[0] | g_iserr[1] | g_iserr[2], 0);
}

static void test_columns(void)
{
    char *a1[] = { (char *)"ps", (char *)"-o", (char *)"pid,comm" };
    CHECK_INT(run(3, a1), PS_EXIT_OK);
    CHECK_STR(g_lines[0], "  PID COMMAND");
    CHECK_STR(g_lines[1], "    2 usb_shell");

    char *a2[] = { (char *)"ps", (char *)"-opid,ppid,user,comm,args" };
    CHECK_INT(run(2, a2), PS_EXIT_OK);
    CHECK_STR(g_lines[0], "  PID  PPID USER     COMMAND         COMMAND");
    CHECK_STR(g_lines[2], "   11     1 root     wifi_daemon     wifi_daemon");
}

static void test_no_process_cap(void)
{
    char *argv[] = { (char *)"ps" };
    g_total = 40;
    CHECK_INT(run(1, argv), PS_EXIT_OK);
    CHECK_INT(g_n, 41);
    CHECK_STR(g_lines[40], "  139 root       0:00 extra");
    CHECK_INT(g_iserr[40], 0);

    g_total = -1;
    CHECK_INT(run(1, argv), PS_EXIT_LIST);
    CHECK_INT(g_n, 2);
    CHECK_STR(g_lines[1], "ps: /proc: cannot list processes");
    CHECK_INT(g_iserr[1], 1);
    g_total = 2;
}

static void test_refusals(void)
{
    char *aux[] = { (char *)"ps", (char *)"aux" };
    CHECK_INT(run(2, aux), PS_EXIT_USAGE);
    CHECK_INT(g_n, 1);
    CHECK_STR(g_lines[0], PS_USAGE);
    CHECK_INT(g_iserr[0], 1);

    char *flag[] = { (char *)"ps", (char *)"-Z" };
    CHECK_INT(run(2, flag), PS_EXIT_USAGE);
    CHECK_STR(g_lines[0], "ps: invalid option -- 'Z'");

    char *col[] = { (char *)"ps", (char *)"-o", (char *)"pid,nope" };
    CHECK_INT(run(3, col), PS_EXIT_USAGE);

    char *none[] = { (char *)"ps", (char *)"-o" };
    CHECK_INT(run(2, none), PS_EXIT_USAGE);
    CHECK_INT(PS_EXIT_USAGE, 1);
}

static void test_status_parser(void)
{
    proc_entry_t e;
    const char *text = "Name:\twifi_daemon\nState:\tS (sleeping)\nPid:\t11\nVmData:\t3 kB\n";
    CHECK_INT(proc_parse_status(text, &e), 0);
    CHECK_STR(e.name, "wifi_daemon");
    CHECK_INT(e.pid, 11);
    CHECK_INT(e.state, 'S');

    CHECK_INT(proc_parse_status("Name:\tx\nState:\tT (stopped)\nPid:\t3\n", &e), 0);
    CHECK_INT(e.state, 'T');

    CHECK_INT(proc_parse_status("Name:\tx\n", &e), -1);
    CHECK_INT(proc_parse_status("Pid:\t4\n", &e), -1);
    CHECK_INT(proc_parse_status("", &e), -1);
}

int main(void)
{
    test_default_table();
    test_columns();
    test_no_process_cap();
    test_refusals();
    test_status_parser();
    return t_report("test_ps_fmt");
}
