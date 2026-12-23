/*
 * MAIN-FIX-02 E2 for `/bin/sh`: the shipped shell_cmds.c in its SHELL_SH build hands
 * a line and its terminator to its console writer (stdout) and to its stderr writer
 * as one write, so a log record cannot separate them. Here each call of the writer
 * is one write().
 */
#define _GNU_SOURCE
#define SHELL_SH 1
#include <stdio.h>

#include "duneos/glob.h"
#include "duneos/tmpfs_store.h"
#include "shell_bg.h"
#include "shell_complete.h"
#include "shell_exec_args.h"
#include "shell_jobs.h"
#include "shell_redir_policy.h"
#include "shell_run_path.h"
#include "shell_script.h"
#include "shell_wait.h"
#include "tassert.h"

#define sh_write stub_sh_write
#include "shell_stubs.h"
#undef sh_write

#define MAX_WRITES 16

static char s_got[MAX_WRITES][600];
static int  s_got_len[MAX_WRITES];
static int  s_nwrites;

static void sh_write(const char *d, int len)
{
    if (s_nwrites < MAX_WRITES && len < (int)sizeof(s_got[0])) {
        memcpy(s_got[s_nwrites], d, (size_t)len);
        s_got[s_nwrites][len] = '\0';
        s_got_len[s_nwrites] = len;
    }
    s_nwrites++;
}

static char s_cwd[256] = "/";

#include "shell_cmds.c"

static void run_line(const char *text)
{
    char *buf = malloc(strlen(text) + 1);
    strcpy(buf, text);
    shell_stubs_reset();
    s_prompt_mode = 1;
    s_cmds_run = s_funcs_def = 0;
    s_nwrites = 0;
    exec_line(buf);
    free(buf);
}

static void test_echo_is_one_write_with_its_newline(void)
{
    run_line("echo __DBT_x:$?");
    CHECK_INT(s_nwrites, 1);
    CHECK_STR(s_got[0], "__DBT_x:0\n");

    run_line("echo -e 'a\\tb'");
    CHECK_INT(s_nwrites, 1);
    CHECK_STR(s_got[0], "a\tb\n");

    run_line("echo -e 'a\\nb'");
    CHECK_INT(s_nwrites, 1);
    CHECK_STR(s_got[0], "a\nb\n");

    run_line("echo -n a");
    CHECK_INT(s_nwrites, 1);
    CHECK_STR(s_got[0], "a");

    run_line("echo -n");
    CHECK_INT(s_nwrites, 0);

    run_line("echo");
    CHECK_INT(s_nwrites, 1);
    CHECK_STR(s_got[0], "\n");
}

static void test_a_long_echo_keeps_its_newline_last(void)
{
    char text[200] = "echo ";
    for (int i = 5; i < 190; i++) text[i] = 'z';
    text[190] = '\0';

    run_line(text);

    CHECK(s_nwrites >= 2);
    CHECK_INT(s_got[s_nwrites - 1][s_got_len[s_nwrites - 1] - 1], '\n');
}

static void test_own_lines_are_one_write(void)
{
    run_line("pwd");
    CHECK_INT(s_nwrites, 1);
    CHECK_STR(s_got[0], "/\n");

    run_line("cd /nowhere");
    CHECK_INT(g_errlog_writes, 1);
    CHECK_STR(g_errlog.buf, "cd: /nowhere: not a directory\n");

    run_line("source /nowhere");
    CHECK_INT(g_errlog_writes, 1);
}

int main(void)
{
    test_echo_is_one_write_with_its_newline();
    test_a_long_echo_keeps_its_newline_last();
    test_own_lines_are_one_write();
    return t_report("test_shell_one_write_sh");
}
