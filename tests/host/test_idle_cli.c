/*
 * tests/host/test_idle_cli.c — the `test_idle` fixture's argument parsing and wait
 * chunking, compiled from the shipped apps/user/test_idle/idle_cli.c.
 */

#include <errno.h>

#include "idle_cli.h"
#include "tassert.h"

static int parse(int argc, char **argv, idle_opts_t *o)
{
    return idle_parse(argc, argv, o);
}

static void test_defaults(void)
{
    char *argv[] = { (char *)"test_idle" };
    idle_opts_t o;
    CHECK_INT(parse(1, argv, &o), 0);
    CHECK_INT((int)o.ms, 30000);
    CHECK_INT(o.mode, IDLE_SLEEP);
}

static void test_duration_and_modes(void)
{
    idle_opts_t o;
    char *a[] = { (char *)"test_idle", (char *)"20000" };
    CHECK_INT(parse(2, a, &o), 0);
    CHECK_INT((int)o.ms, 20000);
    CHECK_INT(o.mode, IDLE_SLEEP);

    char *r[] = { (char *)"test_idle", (char *)"500", (char *)"recv" };
    CHECK_INT(parse(3, r, &o), 0);
    CHECK_INT(o.mode, IDLE_RECV);
    CHECK_INT((int)o.ms, 500);

    char *s[] = { (char *)"test_idle", (char *)"0", (char *)"select" };
    CHECK_INT(parse(3, s, &o), 0);
    CHECK_INT(o.mode, IDLE_SELECT);
    CHECK_INT((int)o.ms, 0);

    char *z[] = { (char *)"test_idle", (char *)"1", (char *)"sleep" };
    CHECK_INT(parse(3, z, &o), 0);
    CHECK_INT(o.mode, IDLE_SLEEP);
}

static void test_refused(void)
{
    idle_opts_t o;
    char *bad_ms[]   = { (char *)"test_idle", (char *)"12x" };
    char *neg[]      = { (char *)"test_idle", (char *)"-5" };
    char *empty[]    = { (char *)"test_idle", (char *)"" };
    char *huge[]     = { (char *)"test_idle", (char *)"99999999999" };
    char *over[]     = { (char *)"test_idle", (char *)"3600001" };
    char *bad_mode[] = { (char *)"test_idle", (char *)"10", (char *)"spin" };
    char *extra[]    = { (char *)"test_idle", (char *)"10", (char *)"recv", (char *)"x" };
    CHECK_INT(parse(2, bad_ms, &o), -EINVAL);
    CHECK_INT(parse(2, neg, &o), -EINVAL);
    CHECK_INT(parse(2, empty, &o), -EINVAL);
    CHECK_INT(parse(2, huge, &o), -EINVAL);
    CHECK_INT(parse(2, over, &o), -EINVAL);
    CHECK_INT(parse(3, bad_mode, &o), -EINVAL);
    CHECK_INT(parse(4, extra, &o), -EINVAL);

    char *max[] = { (char *)"test_idle", (char *)"3600000" };
    CHECK_INT(parse(2, max, &o), 0);
}

static void test_sock_and_spawn(void)
{
    idle_opts_t o;
    char *k[] = { (char *)"test_idle", (char *)"sock", (char *)"15000" };
    CHECK_INT(parse(3, k, &o), 0);
    CHECK_INT(o.mode, IDLE_SOCK);
    CHECK_INT((int)o.ms, 15000);

    char *sp[] = { (char *)"test_idle", (char *)"spawn", (char *)"6", (char *)"20000" };
    CHECK_INT(parse(4, sp, &o), 0);
    CHECK_INT(o.mode, IDLE_SPAWN);
    CHECK_INT((int)o.children, 6);
    CHECK_INT((int)o.ms, 20000);

    char *s1[] = { (char *)"test_idle", (char *)"spawn", (char *)"1", (char *)"0" };
    CHECK_INT(parse(4, s1, &o), 0);

    char *no_ms[]   = { (char *)"test_idle", (char *)"sock" };
    char *bad_ms[]  = { (char *)"test_idle", (char *)"sock", (char *)"x" };
    char *xtra[]    = { (char *)"test_idle", (char *)"sock", (char *)"5", (char *)"6" };
    char *zero[]    = { (char *)"test_idle", (char *)"spawn", (char *)"0", (char *)"10" };
    char *seven[]   = { (char *)"test_idle", (char *)"spawn", (char *)"7", (char *)"10" };
    char *nonum[]   = { (char *)"test_idle", (char *)"spawn", (char *)"a", (char *)"10" };
    char *short_[]  = { (char *)"test_idle", (char *)"spawn", (char *)"3" };
    CHECK_INT(parse(2, no_ms, &o), -EINVAL);
    CHECK_INT(parse(3, bad_ms, &o), -EINVAL);
    CHECK_INT(parse(4, xtra, &o), -EINVAL);
    CHECK_INT(parse(4, zero, &o), -EINVAL);
    CHECK_INT(parse(4, seven, &o), -EINVAL);
    CHECK_INT(parse(4, nonum, &o), -EINVAL);
    CHECK_INT(parse(3, short_, &o), -EINVAL);
}

static void test_chunks_sum_to_the_duration(void)
{
    CHECK_INT((int)idle_next_chunk(0), 0);
    CHECK_INT((int)idle_next_chunk(1), 1);
    CHECK_INT((int)idle_next_chunk(999), 999);
    CHECK_INT((int)idle_next_chunk(1000), 1000);
    CHECK_INT((int)idle_next_chunk(1001), 1000);

    uint32_t left = 20500, total = 0, calls = 0;
    while (left > 0) {
        uint32_t c = idle_next_chunk(left);
        total += c; left -= c; calls++;
    }
    CHECK_INT((int)total, 20500);
    CHECK_INT((int)calls, 21);
}

int main(void)
{
    test_defaults();
    test_duration_and_modes();
    test_refused();
    test_sock_and_spawn();
    test_chunks_sum_to_the_duration();
    return t_report("test_idle_cli");
}
