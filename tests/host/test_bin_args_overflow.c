/*
 * LINUX-01: a line with more words than the bin has argv slots is an error the bin
 * reports, never a shortened argv. duneos_bin_args_raw is the SHIPPED header's.
 */
#define _GNU_SOURCE
#include <stdio.h>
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

int main(void)
{
    snprintf(g_args, sizeof(g_args), "/tmp/lx01_args_%d", (int)getpid());
    setenv("T_ARGS", g_args, 1);
    test_cap();
    unlink(g_args);
    return t_report("test_bin_args_overflow");
}
