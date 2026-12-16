/*
 * test_shell_exec_args.c — SHELL-ARGS-01: the checked exec-args writer and the
 * refusal text, from the shipped apps/system/shell_core/shell_exec_args.h with
 * the file calls injected.
 */
#include <errno.h>
#include <stdio.h>
#include <string.h>

#include "shell_exec_args.h"
#include "tassert.h"

static char   g_file[512];
static size_t g_len;
static int    g_exists;
static int    g_open_err;
static int    g_fail_on_write = -1;
static int    g_short;
static int    g_write_no;
static int    g_close_err;
static int    g_removed;

static void reset(void)
{
    g_len = 0;
    g_exists = 0;
    g_open_err = 0;
    g_fail_on_write = -1;
    g_short = 0;
    g_write_no = 0;
    g_close_err = 0;
    g_removed = 0;
    memset(g_file, 0, sizeof g_file);
}

static int io_open(void *ctx)
{
    (void)ctx;
    if (g_open_err) { errno = g_open_err; return -1; }
    g_exists = 1;
    return 3;
}

static ssize_t io_write(void *ctx, const char *d, size_t n)
{
    (void)ctx;
    int no = g_write_no++;
    if (no == g_fail_on_write) {
        if (g_short) { errno = 0; return (ssize_t)(n / 2); }
        errno = ENOSPC;
        return -1;
    }
    memcpy(g_file + g_len, d, n);
    g_len += n;
    return (ssize_t)n;
}

static int io_close(void *ctx)
{
    (void)ctx;
    if (g_close_err) { errno = g_close_err; return -1; }
    return 0;
}

static void io_remove(void *ctx)
{
    (void)ctx;
    g_exists = 0;
    g_removed = 1;
}

static const exec_args_io_t IO = { io_open, io_write, io_close, io_remove, NULL };

static char *ARGV[] = { (char *)"kill", (char *)"wifi_daemon" };

static void test_success_keeps_the_format(void)
{
    reset();
    CHECK_INT(exec_args_write(&IO, "/sd", 2, ARGV), 0);
    CHECK_STR(g_file, "/sd\n2\nkill\nwifi_daemon\n");
    CHECK(g_exists);
    CHECK(!g_removed);
}

static void test_open_enospc(void)
{
    reset();
    g_open_err = ENOSPC;
    CHECK_INT(exec_args_write(&IO, "/", 2, ARGV), -ENOSPC);
    CHECK(!g_exists);
    CHECK(g_removed);
}

static void test_write_failure_on_every_line(void)
{
    /* writes: cwd, "\n", argc, then two per argument */
    for (int line = 0; line < 7; line++) {
        for (int shortw = 0; shortw < 2; shortw++) {
            reset();
            g_fail_on_write = line;
            g_short = shortw;
            int rc = exec_args_write(&IO, "/", 2, ARGV);
            CHECK(rc < 0);
            CHECK_INT(rc, shortw ? -EIO : -ENOSPC);
            CHECK(!g_exists);
            CHECK(g_removed);
        }
    }
}

static void test_close_failure(void)
{
    reset();
    g_close_err = EIO;
    CHECK_INT(exec_args_write(&IO, "/", 2, ARGV), -EIO);
    CHECK(!g_exists);
    CHECK(g_removed);
}

static void test_refusal_text(void)
{
    char m[160];
    CHECK_INT(exec_args_refusal(m, sizeof m, "kill", -ENOSPC, 18640), SHELL_EXIT_NOEXEC);
    CHECK_STR(m, "kill: cannot pass arguments (/tmp full, 18640 B free) \xe2\x80\x94 command not run");

    char want[160];
    snprintf(want, sizeof want, "kill: cannot pass arguments (%s) \xe2\x80\x94 command not run",
             strerror(EMFILE));
    CHECK_INT(exec_args_refusal(m, sizeof m, "kill", -EMFILE, 18640), 126);
    CHECK_STR(m, want);
}

int main(void)
{
    test_success_keeps_the_format();
    test_open_enospc();
    test_write_failure_on_every_line();
    test_close_failure();
    test_refusal_text();
    return t_report("test_shell_exec_args");
}
