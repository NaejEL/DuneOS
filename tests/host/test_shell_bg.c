/*
 * test_shell_bg.c — SHELL-BG-01, SCRIPT-04, SHELL-RUN-01: the trailing `&` of a
 * statement, `&` as a list separator and which pipelines may run as a job.
 * Built twice: as the line runner reads a line (a trailing `&` on a simple command,
 * its redirections included) and, with -DSHELL_SH, as `sh` does (`&` also ends a
 * statement).
 */
#include <stdio.h>
#include "shell_bg.h"
#include "tassert.h"

static void expect_bg(const char *line, const char *cmd)
{
    size_t cut = 0;
    CHECK_INT(shell_amp_scan(line, &cut, NULL), SHELL_AMP_TRAILING);
    char buf[64];
    strcpy(buf, line);
    buf[cut] = '\0';
    char *p = buf;
    while (*p == ' ') p++;
    char *e = p + strlen(p);
    while (e > p && e[-1] == ' ') *--e = '\0';
    CHECK_STR(p, cmd);
}

static void expect(const char *line, shell_amp_t want)
{
    size_t cut = 0;
    CHECK_INT(shell_amp_scan(line, &cut, NULL), want);
}

static void test_trailing_amp(void)
{
    expect_bg("ls /bin &", "ls /bin");
    expect_bg("ls /bin&", "ls /bin");
    expect_bg("ls /bin  & ", "ls /bin");
    expect_bg("wifi_daemon &", "wifi_daemon");
    /* the redirections go with the command the `&` backgrounds */
    expect_bg("ls /bin > /tmp/o &", "ls /bin > /tmp/o");
    expect_bg("ls /bin >> /tmp/o 2>&1 &", "ls /bin >> /tmp/o 2>&1");
    expect_bg("ls /bin 2> /tmp/e &", "ls /bin 2> /tmp/e");
    expect_bg("cat < /tmp/i > /tmp/o 2>&1 &", "cat < /tmp/i > /tmp/o 2>&1");
#ifdef SHELL_SH
    expect_bg("ls /bin | wc -l &", "ls /bin | wc -l");
    expect_bg("a < f | b > g &", "a < f | b > g");
    expect_bg("a && b &", "a && b");
#endif
}

static void test_not_background(void)
{
    expect("a && b", SHELL_AMP_NONE);
    expect("a || b", SHELL_AMP_NONE);
    expect("echo '&'", SHELL_AMP_NONE);
    expect("echo \"x &\"", SHELL_AMP_NONE);
    expect("echo a\\&", SHELL_AMP_NONE);
    expect("ls /bin", SHELL_AMP_NONE);
#ifdef SHELL_SH
    expect("(a & b)", SHELL_AMP_NONE);
    expect("echo $(a & b)", SHELL_AMP_NONE);
#endif
}

/* A `&` after `&&` or `||` backgrounds more than its own statement: the caller is told. */
static void test_list_flag(void)
{
    size_t cut = 0;
    int    list = 7;
    CHECK_INT(shell_amp_scan("a && b &", &cut, &list), SHELL_AMP_TRAILING);
    CHECK_INT(list, 1);
    CHECK_INT(shell_amp_scan("a || b &", &cut, &list), SHELL_AMP_TRAILING);
    CHECK_INT(list, 1);
    CHECK_INT(shell_amp_scan("a &", &cut, &list), SHELL_AMP_TRAILING);
    CHECK_INT(list, 0);
    CHECK_INT(shell_amp_scan("a && b", &cut, &list), SHELL_AMP_NONE);
    CHECK_INT(list, 1);
    CHECK_INT(shell_amp_scan("echo '&&' &", &cut, &list), SHELL_AMP_TRAILING);
    CHECK_INT(list, 0);
}

static void test_refused(void)
{
#ifndef SHELL_SH
    expect("a | b &", SHELL_AMP_REFUSED);
    expect("a < f | b > g &", SHELL_AMP_REFUSED);
#endif
    expect("a & b", SHELL_AMP_REFUSED);
    expect("a & b &", SHELL_AMP_REFUSED);
    expect("&", SHELL_AMP_REFUSED);
    expect("  &  ", SHELL_AMP_REFUSED);
#ifdef SHELL_SH
    expect("a&b", SHELL_AMP_REFUSED);
#endif
}

#ifdef SHELL_SH

/* The splitter cuts a list at each `&`, which stays on the statement before it. */
static int split(const char *text, char out[][32], int max)
{
    const char *p = text, *s, *e;
    int n = 0, f;
    while ((f = shell_stmt_next(&p, &s, &e)) != 0 && n < max) {
        if (!(f & SHELL_ST_STMT)) continue;
        snprintf(out[n++], 32, "%.*s", (int)(e - s), s);
    }
    return n;
}

static void test_list_separator(void)
{
    char st[8][32];
    CHECK_INT(split("a & b", st, 8), 2);
    CHECK_STR(st[0], "a &");
    CHECK_STR(st[1], "b");
    CHECK_INT(split("a &", st, 8), 1);
    CHECK_STR(st[0], "a &");
    CHECK_INT(split("a & b &", st, 8), 2);
    CHECK_STR(st[1], "b &");
    CHECK_INT(split("a &\nb", st, 8), 2);
    CHECK_INT(split("a &; b", st, 8), 2);
    CHECK_STR(st[1], "b");
    CHECK_INT(split("for i in 1 2; do x & done", st, 8), 3);
    CHECK_STR(st[1], "do x &");
    CHECK_STR(st[2], "done");

    CHECK_INT(split("a && b", st, 8), 1);
    CHECK_INT(split("a || b", st, 8), 1);
    CHECK_INT(split("echo '&' x", st, 8), 1);
    CHECK_INT(split("echo \"x & y\"", st, 8), 1);
    CHECK_INT(split("echo \\& x", st, 8), 1);
    CHECK_INT(split("a&b", st, 8), 1);
    CHECK_INT(split("(a & b); c", st, 8), 2);
    CHECK_STR(st[0], "(a & b)");
    CHECK_INT(split("x=$(a; b); y", st, 8), 2);
    CHECK_STR(st[0], "x=$(a; b)");

    split("a & b", st, 8);
    size_t cut = 0;
    CHECK_INT(shell_amp_scan(st[0], &cut, NULL), SHELL_AMP_TRAILING);
    CHECK_INT(shell_amp_scan(st[1], &cut, NULL), SHELL_AMP_NONE);
}

#else
static void test_list_separator(void) {}
#endif

/* Which commands are external: everything but the shell's own words. */
static int ext_ok(const char *word)
{
    return strcmp(word, "echo") != 0 && strcmp(word, "cd") != 0;
}

static int bg_ok(const char *line)
{
    char buf[128];
    char *stages[8];
    snprintf(buf, sizeof(buf), "%s", line);
    int ns = shell_pipe_split(buf, stages, 8);
    return shell_stream_ok(stages, ns, ext_ok);
}

static void test_job_pipelines(void)
{
    CHECK(bg_ok("ls /bin"));
    CHECK(bg_ok("ls /bin | wc -l"));
    CHECK(bg_ok("ls /bin > /tmp/o"));
    CHECK(bg_ok("a < in | b | c > out"));
    CHECK(bg_ok("a | b | c | d"));
    CHECK(!bg_ok("a | b | c | d | e"));
    CHECK(!bg_ok("echo hi | wc"));
    CHECK(!bg_ok("ls | echo x"));
    CHECK(!bg_ok("echo x"));
    CHECK(!bg_ok("(a; b)"));
    CHECK(!bg_ok("a | (b)"));
    CHECK(!bg_ok("a > f | b"));
    CHECK(!bg_ok("a | b < f"));
    CHECK(!bg_ok("$x"));
    CHECK(bg_ok("/bin/ls"));
    CHECK(bg_ok("./ls a"));
    CHECK(bg_ok("ls \"a | b\""));
    CHECK(bg_ok("grep 'a > b' f"));
}

int main(void)
{
    test_trailing_amp();
    test_list_flag();
    test_not_background();
    test_refused();
    test_list_separator();
    test_job_pipelines();
    return t_report("test_shell_bg");
}
