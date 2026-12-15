/*
 * test_shell_bg.c — SHELL-BG-01: `run -b` option split and the trailing `&`.
 */
#include "shell_bg.h"
#include "tassert.h"

static void test_run_parse(void)
{
    char *bg[] = { "run", "-b", "wifi_daemon", "a", "b" };
    shell_run_req_t r = shell_run_parse(5, bg);
    CHECK_INT(r.mode, SHELL_RUN_BG);
    CHECK_STR(bg[r.app], "wifi_daemon");
    CHECK_INT(5 - r.app - 1, 2);

    char *fg[] = { "run", "hello_world" };
    r = shell_run_parse(2, fg);
    CHECK_INT(r.mode, SHELL_RUN_FG);
    CHECK_STR(fg[r.app], "hello_world");

    char *noapp[] = { "run", "-b" };
    CHECK_INT(shell_run_parse(2, noapp).mode, SHELL_RUN_USAGE);
    char *bare[] = { "run" };
    CHECK_INT(shell_run_parse(1, bare).mode, SHELL_RUN_USAGE);
}

static void expect_bg(const char *line, const char *cmd)
{
    size_t cut = 0;
    CHECK_INT(shell_amp_scan(line, &cut), SHELL_AMP_TRAILING);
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
    CHECK_INT(shell_amp_scan(line, &cut), want);
}

static void test_trailing_amp(void)
{
    expect_bg("ls /bin &", "ls /bin");
    expect_bg("ls /bin&", "ls /bin");
    expect_bg("ls /bin  & ", "ls /bin");
    expect_bg("wifi_daemon &", "wifi_daemon");
}

static void test_not_background(void)
{
    expect("a && b", SHELL_AMP_NONE);
    expect("a || b", SHELL_AMP_NONE);
    expect("echo '&'", SHELL_AMP_NONE);
    expect("echo \"x &\"", SHELL_AMP_NONE);
    expect("echo a\\&", SHELL_AMP_NONE);
    expect("ls /bin", SHELL_AMP_NONE);
}

static void test_refused(void)
{
    expect("a | b &", SHELL_AMP_REFUSED);
    expect("a > f &", SHELL_AMP_REFUSED);
    expect("a < f &", SHELL_AMP_REFUSED);
    expect("a & b", SHELL_AMP_REFUSED);
    expect("a & b &", SHELL_AMP_REFUSED);
    expect("&", SHELL_AMP_REFUSED);
    expect("  &  ", SHELL_AMP_REFUSED);
}

int main(void)
{
    test_run_parse();
    test_trailing_amp();
    test_not_background();
    test_refused();
    return t_report("test_shell_bg");
}
