/*
 * MAIN-FIX-02 E2 — the shipped shell_core.c (the console writer, with
 * shell_cmds.c included as a backend does) writes a line and its CRLF in one
 * write(): a log line taking the console between two writes used to cut the
 * line from its terminator, and the harness's marker never matched.
 */
#define _GNU_SOURCE
#define SHELL_FULL 1
#include <stdio.h>

#include "duneos/glob.h"
#include "duneos/tmpfs_store.h"
#include "shell_bg.h"
#include "shell_complete.h"
#include "shell_exec_args.h"
#include "shell_handoff.h"
#include "shell_redir_policy.h"
#include "shell_run_path.h"
#include "shell_script.h"
#include "shell_wait.h"
#include "tassert.h"

/* shell_core.c defines the real console writers; the stubs' copies are renamed. */
#define sh_out           stub_sh_out
#define sh_outln         stub_sh_outln
#define sh_write         stub_sh_write
#define sh_poll_ctrl_c   stub_sh_poll_ctrl_c
#include "shell_stubs.h"
#undef sh_out
#undef sh_outln
#undef sh_write
#undef sh_poll_ctrl_c

#define CONSOLE_FD 9
#define MAX_WRITES 16

static char   s_got[MAX_WRITES][600];
static int    s_got_len[MAX_WRITES];
static int    s_nwrites;

static ssize_t count_write(int fd, const void *b, size_t n)
{
    if (fd != CONSOLE_FD) return (write)(fd, b, n);
    if (s_nwrites < MAX_WRITES && n < sizeof(s_got[0])) {
        memcpy(s_got[s_nwrites], b, n);
        s_got[s_nwrites][n] = '\0';
        s_got_len[s_nwrites] = (int)n;
    }
    s_nwrites++;
    return (ssize_t)n;
}
#define write(f, b, n) count_write(f, b, n)

#include "shell_core.c"

static void run_line(const char *text)
{
    char buf[256];
    snprintf(buf, sizeof(buf), "%s", text);
    s_nwrites = 0;
    s_fd_w = CONSOLE_FD;
    exec_line(buf);
}

static void test_echo_is_one_write_with_its_crlf(void)
{
    run_line("echo __DBT_x:$?");

    CHECK_INT(s_nwrites, 1);
    CHECK_STR(s_got[0], "__DBT_x:0\r\n");
}

static void test_a_line_longer_than_the_window_keeps_its_terminator_last(void)
{
    char text[200] = "echo ";
    for (int i = 5; i < 190; i++) text[i] = 'z';
    text[190] = '\0';

    run_line(text);

    CHECK(s_nwrites >= 2);
    CHECK_INT(s_got[s_nwrites - 1][s_got_len[s_nwrites - 1] - 2], '\r');
    CHECK_INT(s_got[s_nwrites - 1][s_got_len[s_nwrites - 1] - 1], '\n');
}

static void test_echo_options_keep_one_write(void)
{
    run_line("echo -e 'a\\tb'");
    CHECK_INT(s_nwrites, 1);
    CHECK_STR(s_got[0], "a\tb\r\n");

    run_line("echo -e 'a\\nb'");
    CHECK_INT(s_nwrites, 1);
    CHECK_STR(s_got[0], "a\r\nb\r\n");

    run_line("echo -n a");
    CHECK_INT(s_nwrites, 1);
    CHECK_STR(s_got[0], "a");

    run_line("echo -n");
    CHECK_INT(s_nwrites, 0);

    run_line("echo -e 'a\\cb'");
    CHECK_INT(s_nwrites, 1);
    CHECK_STR(s_got[0], "a");

    run_line("echo");
    CHECK_INT(s_nwrites, 1);
    CHECK_STR(s_got[0], "\r\n");
}

static int total_len(void)
{
    int t = 0;
    for (int i = 0; i < s_nwrites && i < MAX_WRITES; i++) t += s_got_len[i];
    return t;
}

static void run_echo_n(int n)
{
    char text[700] = "echo ";
    memset(text + 5, 'z', (size_t)n);
    text[5 + n] = '\0';
    char *buf = malloc(sizeof(text));
    memcpy(buf, text, sizeof(text));
    s_nwrites = 0;
    s_fd_w = CONSOLE_FD;
    exec_line(buf);
    free(buf);
}

static void test_echo_at_the_window_boundaries(void)
{
    static const int lens[] = { 79, 80, 81, 125, 126, 127, 200, 250 };
    for (size_t k = 0; k < sizeof(lens) / sizeof(lens[0]); k++) {
        int n = lens[k];
        run_echo_n(n);
        CHECK_INT(total_len(), n + 2);
        CHECK(s_nwrites >= 1 && s_nwrites <= MAX_WRITES);
        int last = s_nwrites - 1;
        CHECK_INT(s_got[last][s_got_len[last] - 1], '\n');
        CHECK(s_got_len[last] >= 2 + 1);
        CHECK_INT(s_got[last][s_got_len[last] - 2 - 1], 'z');
        if (n <= 125) CHECK_INT(s_nwrites, 1);
    }
}

int main(void)
{
    test_echo_options_keep_one_write();
    test_echo_is_one_write_with_its_crlf();
    test_a_line_longer_than_the_window_keeps_its_terminator_last();
    test_echo_at_the_window_boundaries();
    return t_report("test_shell_one_write");
}
