#include "duneos/glob.h"
#include "tassert.h"

static void test_star(void)
{
    CHECK_INT(duneos_globmatch("*", "anything"), 1);
    CHECK_INT(duneos_globmatch("*", ""), 1);
    CHECK_INT(duneos_globmatch("b*", "battery.dap"), 1);
    CHECK_INT(duneos_globmatch("b*", "cat.dap"), 0);
    CHECK_INT(duneos_globmatch("*.dap", "ls.dap"), 1);
    CHECK_INT(duneos_globmatch("*.dap", "ls.elf"), 0);
    CHECK_INT(duneos_globmatch("a*c*e", "abcde"), 1);
    CHECK_INT(duneos_globmatch("a*c*e", "abcdf"), 0);
}

static void test_question(void)
{
    CHECK_INT(duneos_globmatch("?", "a"), 1);
    CHECK_INT(duneos_globmatch("?", ""), 0);
    CHECK_INT(duneos_globmatch("a?c", "abc"), 1);
    CHECK_INT(duneos_globmatch("a?c", "ac"), 0);
    CHECK_INT(duneos_globmatch("??", "a"), 0);
}

static void test_class(void)
{
    CHECK_INT(duneos_globmatch("[a-c]x", "bx"), 1);
    CHECK_INT(duneos_globmatch("[a-c]x", "dx"), 0);
    CHECK_INT(duneos_globmatch("[abc]", "b"), 1);
    CHECK_INT(duneos_globmatch("[!x]", "a"), 1);
    CHECK_INT(duneos_globmatch("[!x]", "x"), 0);
    CHECK_INT(duneos_globmatch("[^x]", "a"), 1);
    CHECK_INT(duneos_globmatch("[^x]", "x"), 0);
    CHECK_INT(duneos_globmatch("[a-c]", ""), 0);
}

static void test_edges(void)
{
    CHECK_INT(duneos_globmatch("", ""), 1);
    CHECK_INT(duneos_globmatch("", "a"), 0);
    CHECK_INT(duneos_globmatch("a", ""), 0);
    CHECK_INT(duneos_globmatch("abc", "abc"), 1);
    CHECK_INT(duneos_globmatch("abc", "abd"), 0);
    CHECK_INT(duneos_globmatch("abc", "abcd"), 0);
    CHECK_INT(duneos_globmatch("[a", "a"), 1);
    CHECK_INT(duneos_globmatch("[a", "b"), 0);
    CHECK_INT(duneos_globmatch("[a", ""), 0);
}

int main(void)
{
    test_star();
    test_question();
    test_class();
    test_edges();
    return t_report("test_glob");
}
