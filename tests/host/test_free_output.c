/*
 * MAIN-FIX-02 E1 — the shipped apps/system/bin/free/free.c with six-digit values and
 * more in every column. Built with -fsanitize=address: a write() that reads past the
 * stack buffer the line was formatted into is an ASan report, and every write must be
 * exactly one complete line.
 */
#include <errno.h>
#include <fcntl.h>
#include <setjmp.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "tassert.h"

#define write t_write
#define open  t_open
#define read  t_read
#define close t_close
#define app_main free_app_main

static ssize_t t_write(int fd, const void *buf, size_t n);
static int     t_open(const char *path, int flags, ...);
static ssize_t t_read(int fd, void *buf, size_t n);
static int     t_close(int fd);

static jmp_buf s_exit;
static int     s_status;

void duneos_exit(int code)
{
    s_status = code;
    longjmp(s_exit, 1);
}

#include "../../apps/system/bin/free/free.c"
#include "../../apps/system/bin/free/free_fmt.c"

#undef write
#undef open
#undef read
#undef close

#define MAX_WRITES 16
static char   s_chunk[MAX_WRITES][512];
static size_t s_len[MAX_WRITES];
static int    s_fd[MAX_WRITES];
static int    s_writes;

static const char *s_args;
static const char *s_meminfo;

enum { FD_ARGS = 77, FD_MEMINFO = 78 };

static ssize_t t_write(int fd, const void *buf, size_t n)
{
    if (s_writes < MAX_WRITES && n < sizeof(s_chunk[0])) {
        memcpy(s_chunk[s_writes], buf, n);
        s_chunk[s_writes][n] = '\0';
        s_len[s_writes] = n;
        s_fd[s_writes]  = fd;
    }
    s_writes++;
    return (ssize_t)n;
}

static int t_open(const char *path, int flags, ...)
{
    (void)flags;
    if (strcmp(path, DUNEOS_EXEC_ARGS_PATH) == 0 && s_args) return FD_ARGS;
    if (strcmp(path, "/proc/meminfo") == 0 && s_meminfo) return FD_MEMINFO;
    errno = ENOENT;
    return -1;
}

static ssize_t t_read(int fd, void *buf, size_t n)
{
    const char *src = fd == FD_ARGS ? s_args : s_meminfo;
    size_t len = strlen(src);
    if (len > n) len = n;
    memcpy(buf, src, len);
    return (ssize_t)len;
}

static int t_close(int fd) { (void)fd; return 0; }

static int run(const char *args, const char *meminfo)
{
    s_args    = args;
    s_meminfo = meminfo;
    s_writes  = 0;
    s_status  = 0;
    if (setjmp(s_exit) == 0) free_app_main();
    return s_status;
}

static void check_writes(const char *const *want, int n, int fd)
{
    CHECK_INT(s_writes, n);
    for (int i = 0; i < n && i < s_writes && i < MAX_WRITES; i++) {
        CHECK_STR(s_chunk[i], want[i]);
        CHECK_INT(s_len[i], strlen(want[i]));
        CHECK_INT(s_fd[i], fd);
    }
}

#define HEADER "              total        used        free      shared  buff/cache   available\n"

static void test_every_line_is_one_complete_write_with_six_digit_values(void)
{
    static const char *const want[] = {
        HEADER,
        "Mem:         900001      599999      300002           0           0      300002\n",
        "Swap:             0           0           0\n",
    };
    CHECK_INT(run("/\n1\nfree\n", "MemTotal:       900001 kB\nMemFree:        300002 kB\n"), 0);
    check_writes(want, 3, STDOUT_FILENO);
}

static void test_the_external_ram_in_bytes_stays_whole(void)
{
    static const char *const want[] = {
        HEADER,
        "Mem:     1945598976  1434450944   511148032           0           0   511148032\n",
        "Swap:             0           0           0\n",
    };
    CHECK_INT(run("/\n2\nfree\n-b\n",
                  "MemTotal:       900001 kB\nMemFree:        300002 kB\n"
                  "ExtTotal:       999998 kB\nExtFree:        199166 kB\n"), 0);
    check_writes(want, 3, STDOUT_FILENO);
}

/* The file is longer than free's buffer on a board with a full network ledger: the text
 * is cut there, never read past. */
static void test_a_meminfo_longer_than_the_buffer(void)
{
    static char text[MEMINFO_MAX + 600];
    strcpy(text, "MemTotal:       900001 kB\nMemFree:        300002 kB\n");
    memset(text + strlen(text), 'x', sizeof(text) - 1 - strlen(text));
    CHECK_INT(run("/\n1\nfree\n", text), 0);
    CHECK_INT(s_writes, 3);
}

static void test_a_line_longer_than_the_buffer_is_cut_and_never_read_past(void)
{
    char line[FREE_LINE_MAX + 100];
    memset(line, 'y', sizeof(line) - 1);
    line[sizeof(line) - 1] = '\0';
    s_writes = 0;
    say(line, 1, NULL);
    CHECK_INT(s_writes, 1);
    CHECK_INT(s_len[0], FREE_LINE_MAX - 1);
    CHECK_INT(s_fd[0], STDERR_FILENO);
}

static void test_a_refusal_is_two_complete_lines_on_stderr(void)
{
    static const char *const want[] = { "free: invalid option -- 'x'\n", FREE_USAGE "\n" };
    CHECK_INT(run("/\n2\nfree\n-x\n", "MemTotal: 1 kB\nMemFree: 1 kB\n"), 1);
    check_writes(want, 2, STDERR_FILENO);
}

static void test_no_meminfo_is_an_error(void)
{
    CHECK_INT(run("/\n1\nfree\n", NULL), 1);
    CHECK_INT(run("/\n1\nfree\n", "MemTotal: 3 kB\n"), 1);
    CHECK_INT(run(NULL, "MemTotal: 1 kB\nMemFree: 1 kB\n"), 1);
}

int main(void)
{
    test_every_line_is_one_complete_write_with_six_digit_values();
    test_the_external_ram_in_bytes_stays_whole();
    test_a_meminfo_longer_than_the_buffer();
    test_a_line_longer_than_the_buffer_is_cut_and_never_read_past();
    test_a_refusal_is_two_complete_lines_on_stderr();
    test_no_meminfo_is_an_error();
    return t_report("test_free_output");
}
