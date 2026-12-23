/*
 * tests/host/test_sleep_cli.c — the operands of `sleep`, from the shipped sleep_cli.c.
 */

#include "sleep_cli.h"
#include "tassert.h"

static int parse(uint64_t *ms, int n, ...)
{
    char *argv[8] = { (char *)"sleep" };
    __builtin_va_list ap;
    __builtin_va_start(ap, n);
    for (int i = 0; i < n; i++) argv[i + 1] = __builtin_va_arg(ap, char *);
    __builtin_va_end(ap);
    return sleep_parse(n + 1, argv, ms);
}

int main(void)
{
    uint64_t ms = 99;

    CHECK_INT(parse(&ms, 1, "1"), 0);
    CHECK_INT(ms, 1000);
    CHECK_INT(parse(&ms, 1, "2s"), 0);
    CHECK_INT(ms, 2000);
    CHECK_INT(parse(&ms, 1, "3m"), 0);
    CHECK_INT(ms, 180000);
    CHECK_INT(parse(&ms, 1, "1h"), 0);
    CHECK_INT(ms, 3600000);
    CHECK_INT(parse(&ms, 1, "1d"), 0);
    CHECK_INT(ms, 86400000);
    CHECK_INT(parse(&ms, 1, "0"), 0);
    CHECK_INT(ms, 0);

    CHECK_INT(parse(&ms, 1, "0.5"), 0);
    CHECK_INT(ms, 500);
    CHECK_INT(parse(&ms, 1, "1.25"), 0);
    CHECK_INT(ms, 1250);
    CHECK_INT(parse(&ms, 1, "0.5m"), 0);
    CHECK_INT(ms, 30000);
    CHECK_INT(parse(&ms, 1, ".5"), 0);
    CHECK_INT(ms, 500);

    CHECK_INT(parse(&ms, 3, "1m", "30", "1h"), 0);
    CHECK_INT(ms, 60000 + 30000 + 3600000);

    CHECK_INT(parse(&ms, 0), -1);
    CHECK_INT(parse(&ms, 1, "abc"), -1);
    CHECK_INT(parse(&ms, 1, "1x"), -1);
    CHECK_INT(parse(&ms, 1, "1ss"), -1);
    CHECK_INT(parse(&ms, 1, ""), -1);
    CHECK_INT(parse(&ms, 1, "."), -1);
    CHECK_INT(parse(&ms, 1, "s"), -1);
    CHECK_INT(parse(&ms, 2, "1", "bad"), -1);
    CHECK_INT(parse(&ms, 1, "99999999999999999999"), -1);
    CHECK_INT(parse(&ms, 1, "99999999999d"), -1);

    return t_report("test_sleep_cli");
}
