/*
 * SCRIPT-01: is the text typed so far a whole command? From the shipped
 * shell_complete.h: line continuation, the completeness check the readers and
 * the script loader share, and the block accumulator.
 */
#include <stdlib.h>

#include "shell_complete.h"
#include "tassert.h"

#define COMPLETE SHELL_INPUT_COMPLETE
#define MORE     SHELL_INPUT_MORE
#define ERROR    SHELL_INPUT_ERROR

static shell_input_t check(const char *t)
{
    return shell_input_check(t, NULL);
}

static const char *missing_of(const char *t)
{
    const char *m = NULL;
    shell_input_check(t, &m);
    return m;
}

static void test_plain_lines(void)
{
    CHECK_INT(check(""), COMPLETE);
    CHECK_INT(check("echo hi"), COMPLETE);
    CHECK_INT(check("a=1; b=2 && echo $a$b"), COMPLETE);
    CHECK_INT(check("# only a comment"), COMPLETE);
    CHECK_INT(check("echo fi done esac }"), COMPLETE);
}

static void test_each_block_kind(void)
{
    CHECK_INT(check("if true; then echo a"), MORE);
    CHECK_STR(missing_of("if true; then echo a"), "fi");
    CHECK_INT(check("if true; then echo a; fi"), COMPLETE);
    CHECK_INT(check("if true; then echo a; else echo b; fi"), COMPLETE);
    CHECK_INT(check("if a; then b; elif c; then d"), MORE);

    CHECK_INT(check("for i in 1 2; do echo $i"), MORE);
    CHECK_STR(missing_of("for i in 1 2; do echo $i"), "done");
    CHECK_INT(check("for i in 1 2; do echo $i; done"), COMPLETE);
    CHECK_INT(check("while true; do"), MORE);
    CHECK_INT(check("while true; do break; done"), COMPLETE);

    CHECK_INT(check("case $x in"), MORE);
    CHECK_STR(missing_of("case $x in"), "esac");
    CHECK_INT(check("case $x in a) echo 1;;"), MORE);
    CHECK_INT(check("case $x in a) echo 1;; esac"), COMPLETE);
    CHECK_INT(check("case $x in a) echo 1; esac"), COMPLETE);
    CHECK_INT(check("case $x in\na|b) echo 1\n;;\n*) echo 2\n;;\nesac"), COMPLETE);
    CHECK_INT(check("case $x in\n(a) echo 1;;\nesac"), COMPLETE);
    CHECK_INT(check("case $x in\na) echo 1\n"), MORE);

    CHECK_INT(check("f() {"), MORE);
    CHECK_STR(missing_of("f() {"), "}");
    CHECK_INT(check("f() { echo a"), MORE);
    CHECK_INT(check("f() { echo a; }"), COMPLETE);
    CHECK_INT(check("f()"), MORE);
    CHECK_INT(check("f()\n{\necho a\n}"), COMPLETE);
    CHECK_INT(check("f ( ) {\n}"), COMPLETE);
}

static void test_nesting_pairs(void)
{
    CHECK_INT(check("if a; then for i in 1; do echo; done; fi"), COMPLETE);
    CHECK_INT(check("if a; then for i in 1; do echo; done"), MORE);
    CHECK_STR(missing_of("if a; then for i in 1; do echo; done"), "fi");
    CHECK_INT(check("if a; then for i in 1; do echo"), MORE);
    CHECK_STR(missing_of("if a; then for i in 1; do echo"), "done");

    CHECK_INT(check("for i in 1; do if a; then echo; fi; done"), COMPLETE);
    CHECK_INT(check("while a; do case $x in a) echo;; esac; done"), COMPLETE);
    CHECK_INT(check("while a; do case $x in a) echo;; esac"), MORE);
    CHECK_STR(missing_of("while a; do case $x in a) echo;; esac"), "done");

    CHECK_INT(check("case $x in a) if b; then c; fi;; esac"), COMPLETE);
    CHECK_INT(check("case $x in a) if b; then c;; esac"), ERROR);
    CHECK_INT(check("case $x in a) for i in 1; do echo; done;; b) echo;; esac"), COMPLETE);

    CHECK_INT(check("f() { if a; then b; fi; }"), COMPLETE);
    CHECK_INT(check("f() { if a; then b; }"), ERROR);
    CHECK_INT(check("f() { for i in 1; do echo; done; case $x in a) echo;; esac; }"), COMPLETE);
    CHECK_INT(check("f() { g() { echo; }; g; }"), COMPLETE);
    CHECK_INT(check("f() { g() { echo; }"), MORE);
    CHECK_INT(check("if a; then f() { echo; }; fi"), COMPLETE);
    CHECK_INT(check("if a; then f() {\necho\n}\nfi"), COMPLETE);
}

static void test_stray_closers(void)
{
    CHECK_INT(check("fi"), ERROR);
    CHECK_INT(check("done"), ERROR);
    CHECK_INT(check("esac"), ERROR);
    CHECK_INT(check("}"), ERROR);
    CHECK_INT(check("if a; then b; fi; fi"), ERROR);
    CHECK_INT(check("for i in 1; do echo; fi"), ERROR);
    CHECK_INT(check("if a; then b; done"), ERROR);
    CHECK_INT(check("echo a;; echo b"), ERROR);
    CHECK_INT(check("{ echo a; }"), ERROR);
    CHECK_INT(check("f()\necho a"), ERROR);
}

static void test_quotes_and_comments(void)
{
    CHECK_INT(check("echo 'if' \"for\" while case"), COMPLETE);
    CHECK_INT(check("echo \"fi\"; echo 'done'"), COMPLETE);
    CHECK_INT(check("# if true; then\necho x"), COMPLETE);
    CHECK_INT(check("if a; then b; fi # for i in 1"), COMPLETE);
    CHECK_INT(check("echo 'a;b' && echo \"c;d\""), COMPLETE);
    CHECK_INT(check("if x; then echo '"), MORE);
    CHECK_INT(check("echo it's\nfi"), ERROR);
    CHECK_INT(check("case $x in\n'a)') echo;;\nesac"), COMPLETE);
    CHECK_INT(check("case \"a b\" in \"a b\") echo q;; esac"), COMPLETE);
}

static void test_backslash(void)
{
    CHECK_INT(check("echo a \\"), MORE);
    CHECK_INT(check("echo a \\\r"), MORE);
    CHECK_INT(check("echo a \\\nb"), COMPLETE);
    CHECK_INT(check("echo a \\\r\nb"), COMPLETE);
    CHECK_INT(check("if a; then \\\n echo; \\\nfi"), COMPLETE);
    CHECK_INT(check("echo 'a\\'"), COMPLETE);
    CHECK_INT(check("echo a\\\\"), COMPLETE);
}

static void test_join_lines(void)
{
    char b[512];
    strcpy(b, "echo a \\\nb");
    CHECK_INT(shell_join_lines(b), 8);
    CHECK_STR(b, "echo a b");
    strcpy(b, "echo a \\\r\nb\\\nc");
    CHECK_INT(shell_join_lines(b), 9);
    CHECK_STR(b, "echo a bc");
    strcpy(b, "echo 'a\\\nb'");
    CHECK(shell_join_lines(b) > 0);
    CHECK_STR(b, "echo 'a\\\nb'");
    strcpy(b, "# comment \\\necho x");
    shell_join_lines(b);
    CHECK_STR(b, "# comment \\\necho x");
    strcpy(b, "echo no join\nsecond");
    shell_join_lines(b);
    CHECK_STR(b, "echo no join\nsecond");
    strcpy(b, "echo \"a\\\nb\"");
    shell_join_lines(b);
    CHECK_STR(b, "echo \"ab\"");

    char big[1024];
    int n = sprintf(big, "echo ");
    memset(big + n, 'a', 140);
    n += 140;
    n += sprintf(big + n, "\\\n");
    memset(big + n, 'b', 140);
    n += 140;
    big[n] = '\0';
    CHECK_INT(shell_join_lines(big), -1);

    n = sprintf(big, "echo ");
    memset(big + n, 'a', 100);
    n += 100;
    n += sprintf(big + n, "\\\n");
    memset(big + n, 'b', 100);
    n += 100;
    big[n] = '\0';
    CHECK_INT(shell_join_lines(big), 205);

    n = sprintf(big, "echo ");
    memset(big + n, 'a', 140);
    n += 140;
    n += sprintf(big + n, ";");
    memset(big + n, 'b', 140);
    n += 140;
    big[n] = '\0';
    CHECK(shell_join_lines(big) > 0);
}

static void test_block_accumulator(void)
{
    char blk[64];
    int len = shell_block_add(blk, 0, sizeof(blk), "for i in 1 2");
    CHECK_INT(len, 12);
    CHECK_INT(check(blk), MORE);
    len = shell_block_add(blk, len, sizeof(blk), "do");
    CHECK_STR(blk, "for i in 1 2\ndo");
    CHECK_INT(check(blk), MORE);
    len = shell_block_add(blk, len, sizeof(blk), "done");
    CHECK_STR(blk, "for i in 1 2\ndo\ndone");
    CHECK_INT(check(blk), COMPLETE);

    char tiny[8];
    CHECK_INT(shell_block_add(tiny, 0, sizeof(tiny), "12345678"), -1);
    CHECK_INT(shell_block_add(tiny, 0, sizeof(tiny), "1234567"), 7);
    CHECK_INT(shell_block_add(tiny, 7, sizeof(tiny), "x"), -1);
}

static void test_depth_bound(void)
{
    char b[512] = "";
    for (int i = 0; i < SHELL_BLOCK_DEPTH_MAX; i++) strcat(b, "if a; then ");
    CHECK_INT(check(b), MORE);
    strcat(b, "if a; then ");
    CHECK_INT(check(b), ERROR);
}

#ifdef SHELL_INTERP
static void test_subshell_groups(void)
{
    CHECK_INT(check("(echo a)"), COMPLETE);
    CHECK_INT(check("(echo a"), MORE);
    CHECK_STR(missing_of("(echo a"), ")");
    CHECK_INT(check("(echo a;\n echo b"), MORE);
    CHECK_INT(check("(echo a;\n echo b\n)"), COMPLETE);
    CHECK_INT(check("(if a; then b"), MORE);
    CHECK_INT(check("(if a; then b; fi)"), COMPLETE);
    CHECK_INT(check("(case x in x) echo;; esac)"), COMPLETE);
    CHECK_INT(check("(echo ')')"), COMPLETE);
    CHECK_INT(check("(echo a # )\n)"), COMPLETE);
    CHECK_INT(check("(case x in x) for i in 1 2; do echo $i; done;; esac)"), COMPLETE);
    CHECK_INT(check("(a); (b)"), COMPLETE);
    CHECK_INT(check("(a) && (b"), MORE);
    CHECK_INT(check("(for i in 1; do echo; done)"), COMPLETE);
    CHECK_INT(check("(for i in 1; do echo)"), ERROR);
    CHECK_INT(check("( ( (echo) ) )"), COMPLETE);
    CHECK_INT(check("( ( ( (echo) ) ) )"), ERROR);
    CHECK_INT(check("(if a; then (if b; then (echo) fi) fi)"), ERROR);
}
#else
/* The line runner does not read a group: `(` is sh's to run, never a block. */
static void test_subshell_groups(void)
{
    CHECK_INT(check("(echo a)"), COMPLETE);
    CHECK_INT(check("(echo a"), COMPLETE);
    CHECK_INT(check("echo $(echo a"), COMPLETE);
}
#endif

static void test_prompt(void)
{
    CHECK_STR(SHELL_PROMPT2, "> ");
}

int main(void)
{
    test_plain_lines();
    test_each_block_kind();
    test_nesting_pairs();
    test_stray_closers();
    test_quotes_and_comments();
    test_backslash();
    test_join_lines();
    test_block_accumulator();
    test_depth_bound();
    test_subshell_groups();
    test_prompt();
    return t_report("test_shell_complete");
}
