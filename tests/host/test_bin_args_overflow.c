/*
 * LINUX-01: a line with more words than the bin has argv slots is an error the bin
 * reports, never a shortened argv. duneos_bin_args_raw is the SHIPPED header's.
 */
#define _GNU_SOURCE
#include <stdio.h>
#include <setjmp.h>
#include <stdlib.h>

#include <duneos/bin_args.h>
#include "tassert.h"

static char g_args[64];

static void put_args(int argc)
{
    FILE *f = fopen(g_args, "w");
    fprintf(f, "/\n%d\n", argc);
    for (int i = 0; i < argc; i++) {
        if (i) fprintf(f, "a%d\n", i);
        else fprintf(f, "cmd\n");
    }
    fclose(f);
}

static void test_cap(void)
{
    char buf[DUNEOS_EXEC_ARGS_BUF_SIZE];
    char *argv[4];
    char *cwd;

    put_args(3);
    CHECK_INT(duneos_bin_args_raw(buf, sizeof(buf), &cwd, argv, 4), 3);
    CHECK_STR(argv[0], "cmd");
    CHECK_STR(argv[2], "a2");

    put_args(4);
    CHECK_INT(duneos_bin_args_raw(buf, sizeof(buf), &cwd, argv, 4), 4);

    put_args(5);
    CHECK_INT(duneos_bin_args_raw(buf, sizeof(buf), &cwd, argv, 4), -E2BIG);
    CHECK_STR(argv[0], "cmd");

    put_args(40);
    CHECK_INT(duneos_bin_args_raw(buf, sizeof(buf), &cwd, argv, 4), -E2BIG);
}

static jmp_buf g_exit;
static int     g_exit_code = -1;

void duneos_exit(int code)
{
    g_exit_code = code;
    longjmp(g_exit, 1);
}

static void put_stdin_path(const char *path)
{
    FILE *f = fopen(g_args, "w");
    fprintf(f, "/\n3\ncmd\n%s\n%s\n", DUNEOS_STDIN_MARK, path);
    fclose(f);
}

static int run_args(const char *path)
{
    char  buf[DUNEOS_EXEC_ARGS_BUF_SIZE];
    char *argv[8];
    char *cwd;
    int   argc = -1;

    put_stdin_path(path);
    g_exit_code = -1;
    if (setjmp(g_exit) == 0) argc = duneos_bin_args(buf, sizeof(buf), &cwd, argv, 8);
    return argc;
}

static void test_stdin_path_is_never_cut(void)
{
    char longpath[300];

    CHECK_INT(run_args("/nonexistent/fits"), 3);
    CHECK_INT(g_exit_code, -1);

    memset(longpath, 'a', sizeof(longpath));
    longpath[0] = '/';
    longpath[299] = '\0';
    CHECK_INT(run_args(longpath), -1);
    CHECK_INT(g_exit_code, 1);

    longpath[255] = '\0';
    CHECK_INT(run_args(longpath), 3);
    CHECK_INT(g_exit_code, -1);

    longpath[254] = '\0';
    longpath[0] = '/';
    CHECK_INT(run_args(longpath), 3);
}

static int run_args_rel(const char *cwd, const char *name)
{
    char  buf[DUNEOS_EXEC_ARGS_BUF_SIZE];
    char *argv[8];
    char *c;
    int   argc = -1;
    FILE *f = fopen(g_args, "w");

    fprintf(f, "%s\n3\ncmd\n%s\n%s\n", cwd, DUNEOS_STDIN_MARK, name);
    fclose(f);
    g_exit_code = -1;
    if (setjmp(g_exit) == 0) argc = duneos_bin_args(buf, sizeof(buf), &c, argv, 8);
    return argc;
}

static void test_relative_stdin_path_is_never_cut(void)
{
    char name[300];

    memset(name, 'b', sizeof(name));
    name[250] = '\0';
    CHECK_INT(run_args_rel("/dir", name), 3);
    CHECK_INT(g_exit_code, -1);

    name[250] = 'b';
    name[251] = '\0';
    CHECK_INT(run_args_rel("/dir", name), -1);
    CHECK_INT(g_exit_code, 1);
}

int main(void)
{
    snprintf(g_args, sizeof(g_args), "/tmp/lx01_args_%d", (int)getpid());
    setenv("T_ARGS", g_args, 1);
    test_cap();
    test_stdin_path_is_never_cut();
    test_relative_stdin_path_is_never_cut();
    unlink(g_args);
    return t_report("test_bin_args_overflow");
}
