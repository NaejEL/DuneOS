/*
 * SHELL-SPAWN-01: the pure decisions of "run a command as a child and wait for
 * it", from the shipped shell_wait.h.
 */
#include <stddef.h>

#include "shell_wait.h"
#include "tassert.h"

static void test_ctrl_c_and_type_ahead(void)
{
    shell_ahead_t a = { .len = 0 };
    CHECK_INT(shell_ahead_scan(&a, "ls", 2), 0);
    CHECK_INT(shell_ahead_scan(&a, "a\x03" "b", 3), 1);
    CHECK_INT(a.len, 4);
    char c = 0;
    const char *want = "lsab";
    for (int i = 0; i < 4; i++) {
        CHECK_INT(shell_ahead_pop(&a, &c), 1);
        CHECK_INT(c, want[i]);
    }
    CHECK_INT(shell_ahead_pop(&a, &c), 0);
}

static void test_type_ahead_bounded(void)
{
    shell_ahead_t a = { .len = 0 };
    char big[SHELL_AHEAD_MAX + 50];
    memset(big, 'k', sizeof(big));
    CHECK_INT(shell_ahead_scan(&a, big, (int)sizeof(big)), 0);
    CHECK_INT(a.len, SHELL_AHEAD_MAX);
    /* Ctrl-C is still seen with the buffer full. */
    CHECK_INT(shell_ahead_scan(&a, "\x03", 1), 1);
    CHECK_INT(a.len, SHELL_AHEAD_MAX);
}

static void test_nesting_bounds(void)
{
    CHECK(shell_nest_ok(0, SHELL_NEST_SOURCE_MAX));
    CHECK(shell_nest_ok(SHELL_NEST_SOURCE_MAX - 1, SHELL_NEST_SOURCE_MAX));
    CHECK(!shell_nest_ok(SHELL_NEST_SOURCE_MAX, SHELL_NEST_SOURCE_MAX));
    CHECK(!shell_nest_ok(SHELL_NEST_CAPTURE_MAX, SHELL_NEST_CAPTURE_MAX));
    CHECK(!shell_nest_ok(-1, SHELL_NEST_CAPTURE_MAX));
    CHECK_INT(SHELL_NEST_SOURCE_MAX, 1);
    CHECK_INT(SHELL_NEST_CAPTURE_MAX, 2);
    CHECK_INT(SHELL_PIPE_LEVELS, 4);
}

static void test_statuses(void)
{
    CHECK_INT(shell_spawn_status(0), 0);
    CHECK_INT(shell_spawn_status(-12), 126);
    CHECK_INT(shell_spawn_status(-16), 126);
    CHECK_INT(SHELL_EXIT_NOTFOUND, 127);
}

static void test_stream_stage_word(void)
{
    char w[16];
    CHECK(shell_plain_word("  grep -i x", w, sizeof(w)));
    CHECK_STR(w, "grep");
    CHECK(shell_plain_word("wc>out", w, sizeof(w)));
    CHECK_STR(w, "wc");
    CHECK(shell_plain_word("a.b-c_d+e", w, sizeof(w)));
    CHECK(!shell_plain_word("$CMD x", w, sizeof(w)));
    CHECK(!shell_plain_word("\"ls\" x", w, sizeof(w)));
    CHECK(!shell_plain_word("$(echo ls)", w, sizeof(w)));
    CHECK(!shell_plain_word("", w, sizeof(w)));
    CHECK(!shell_plain_word("<in grep", w, sizeof(w)));
    CHECK(!shell_plain_word("averyveryverylongcommandname", w, sizeof(w)));
}

static void test_stream_redirs(void)
{
    CHECK(shell_stream_redirs_ok(0, 3, 1, 0));
    CHECK(!shell_stream_redirs_ok(1, 3, 1, 0));
    CHECK(shell_stream_redirs_ok(2, 3, 0, 1));
    CHECK(!shell_stream_redirs_ok(0, 3, 0, 1));
    CHECK(!shell_stream_redirs_ok(1, 3, 0, 1));
    CHECK(shell_stream_redirs_ok(1, 3, 0, 0));
    CHECK_INT(SHELL_STREAM_MAX, 4);
}

int main(void)
{
    test_ctrl_c_and_type_ahead();
    test_type_ahead_bounded();
    test_nesting_bounds();
    test_statuses();
    test_stream_stage_word();
    test_stream_redirs();
    return t_report("test_shell_wait");
}
