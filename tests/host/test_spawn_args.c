/*
 * POSIX-05: the argument block posix_spawn hands a child, from the shipped
 * spawn_core.c, read back by the shipped duneos_bin_args_raw. The kernel writes
 * it to /tmp/.exec_args.<pid> itself: nothing here needs a file permission.
 */
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <unistd.h>

#define DUNEOS_EXEC_ARGS_PATH "spawn_args_test.tmp"
#include "duneos/bin_args.h"
#include "duneos/child_table.h"
#include "duneos/spawn_core.h"
#include "tassert.h"

static void put(const char *blk, size_t len)
{
    FILE *f = fopen(DUNEOS_EXEC_ARGS_PATH, "w");
    CHECK(f != NULL);
    if (!f) return;
    CHECK(fwrite(blk, 1, len, f) == len);
    fclose(f);
}

static void test_round_trip(void)
{
    char *const argv[] = { "test_spawn", "child", "7", NULL };
    char blk[DUNEOS_EXEC_ARGS_BUF_SIZE];
    size_t len = 0;
    CHECK_INT(duneos_spawn_args_encode(DUNEOS_SPAWN_CWD, argv, blk, sizeof(blk), &len), 0);
    CHECK_INT(len, (long)strlen(blk));
    put(blk, len);

    char buf[DUNEOS_EXEC_ARGS_BUF_SIZE];
    char *cwd = NULL, *out[8];
    int argc = duneos_bin_args_raw(buf, sizeof(buf), &cwd, out, 8);
    CHECK_INT(argc, 3);
    CHECK_STR(cwd, "/sd");
    CHECK_STR(out[0], "test_spawn");
    CHECK_STR(out[1], "child");
    CHECK_STR(out[2], "7");
    unlink(DUNEOS_EXEC_ARGS_PATH);
}

static void test_one_entry_and_empty_strings(void)
{
    char *const one[] = { "ls", NULL };
    char blk[DUNEOS_EXEC_ARGS_BUF_SIZE];
    size_t len;
    CHECK_INT(duneos_spawn_args_encode("/sd", one, blk, sizeof(blk), &len), 0);
    put(blk, len);
    char buf[DUNEOS_EXEC_ARGS_BUF_SIZE];
    char *cwd, *out[4];
    CHECK_INT(duneos_bin_args_raw(buf, sizeof(buf), &cwd, out, 4), 1);
    CHECK_STR(out[0], "ls");

    char *const blank[] = { "x", "", "y", NULL };
    CHECK_INT(duneos_spawn_args_encode("/sd", blank, blk, sizeof(blk), &len), 0);
    put(blk, len);
    CHECK_INT(duneos_bin_args_raw(buf, sizeof(buf), &cwd, out, 4), 3);
    CHECK_STR(out[1], "");
    CHECK_STR(out[2], "y");
    unlink(DUNEOS_EXEC_ARGS_PATH);
}

static void test_refusals(void)
{
    char blk[DUNEOS_EXEC_ARGS_BUF_SIZE];
    size_t len = 99;

    CHECK_INT(duneos_spawn_args_encode("/sd", NULL, blk, sizeof(blk), &len), -EINVAL);
    char *const none[] = { NULL };
    CHECK_INT(duneos_spawn_args_encode("/sd", none, blk, sizeof(blk), &len), -EINVAL);
    char *const nl[] = { "a", "b\nc", NULL };
    CHECK_INT(duneos_spawn_args_encode("/sd", nl, blk, sizeof(blk), &len), -EINVAL);
    char *const cr[] = { "a\r", NULL };
    CHECK_INT(duneos_spawn_args_encode("/sd", cr, blk, sizeof(blk), &len), -EINVAL);
    char *const ok[] = { "a", NULL };
    CHECK_INT(duneos_spawn_args_encode("/s\nd", ok, blk, sizeof(blk), &len), -EINVAL);
}

/* The child reads at most DUNEOS_EXEC_ARGS_BUF_SIZE - 1 bytes. */
static void test_size_bound(void)
{
    char big[600];
    memset(big, 'a', sizeof(big) - 1);
    big[sizeof(big) - 1] = '\0';
    char *const over[] = { "t", big, NULL };
    char blk[DUNEOS_EXEC_ARGS_BUF_SIZE];
    size_t len = 0;
    CHECK_INT(duneos_spawn_args_encode(DUNEOS_SPAWN_CWD, over, blk, sizeof(blk), &len), -E2BIG);

    /* exactly the most the child reads fits: "/sd\n" "2\n" "t\n" + the rest */
    size_t room = DUNEOS_SPAWN_ARGS_MAX - (strlen("/sd\n2\nt\n") + 1);
    char fit[600];
    memset(fit, 'b', room);
    fit[room] = '\0';
    char *const edge[] = { "t", fit, NULL };
    CHECK_INT(duneos_spawn_args_encode(DUNEOS_SPAWN_CWD, edge, blk, sizeof(blk), &len), 0);
    CHECK_INT(len, DUNEOS_SPAWN_ARGS_MAX);
    put(blk, len);
    char buf[DUNEOS_EXEC_ARGS_BUF_SIZE];
    char *cwd, *out[4];
    CHECK_INT(duneos_bin_args_raw(buf, sizeof(buf), &cwd, out, 4), 2);
    CHECK_INT(strlen(out[1]), room);

    fit[room] = 'b';
    fit[room + 1] = '\0';
    CHECK_INT(duneos_spawn_args_encode(DUNEOS_SPAWN_CWD, edge, blk, sizeof(blk), &len), -E2BIG);
    unlink(DUNEOS_EXEC_ARGS_PATH);

    /* a small buffer is a refusal, never a truncated block */
    char *const small[] = { "t", "abcdefgh", NULL };
    char tiny[12];
    CHECK_INT(duneos_spawn_args_encode(DUNEOS_SPAWN_CWD, small, tiny, sizeof(tiny), &len), -E2BIG);
}

/* The child opens the shell's name; the kernel serves the pid's own file. */
static void test_per_pid_name(void)
{
    char name[40];
    duneos_child_args_name(31, name, sizeof(name));
    CHECK_STR(name, "/tmp/.exec_args.31");
    CHECK_STR(duneos_child_args_open_path("/tmp/.exec_args", 31, O_RDONLY, name, sizeof(name)),
              "/tmp/.exec_args.31");
}

int main(void)
{
    test_round_trip();
    test_one_entry_and_empty_strings();
    test_refusals();
    test_size_bound();
    test_per_pid_name();
    return t_report("test_spawn_args");
}
