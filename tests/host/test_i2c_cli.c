/*
 * tests/host/test_i2c_cli.c — the `i2c_watch` bin's argument parsing and the i2c-tools number parser it shares,
 * compiled from the shipped apps/system/bin/i2c_watch/i2c_watch_cli.c.
 */
#include <errno.h>
#include <stdint.h>

#include "i2c_watch_cli.h"
#include "tassert.h"

static int parse(i2cw_args_t *a, int argc, char **argv) { return i2cw_parse(argc, argv, a); }

static void test_numbers(void)
{
    uint32_t v;
    CHECK_INT(i2ct_parse_num("0x3c", 255, &v), 0);  CHECK_INT(v, 0x3c);
    CHECK_INT(i2ct_parse_num("0X3C", 255, &v), 0);  CHECK_INT(v, 0x3c);
    CHECK_INT(i2ct_parse_num("60", 255, &v), 0);    CHECK_INT(v, 60);
    CHECK_INT(i2ct_parse_num("0", 255, &v), 0);     CHECK_INT(v, 0);
    CHECK_INT(i2ct_parse_num("255", 255, &v), 0);
    CHECK_INT(i2ct_parse_num("256", 255, &v), -EINVAL);
    CHECK_INT(i2ct_parse_num("0x100", 255, &v), -EINVAL);
    CHECK_INT(i2ct_parse_num("0x", 255, &v), -EINVAL);
    CHECK_INT(i2ct_parse_num("", 255, &v), -EINVAL);
    CHECK_INT(i2ct_parse_num("12z", 255, &v), -EINVAL);
    CHECK_INT(i2ct_parse_num("0xg", 255, &v), -EINVAL);
    CHECK_INT(i2ct_parse_num("-1", 255, &v), -EINVAL);
    CHECK_INT(i2ct_parse_num("99999999999", 255, &v), -EINVAL);
}

static void test_reg_bytes(void)
{
    uint8_t b[2];
    CHECK_INT(i2ct_reg_bytes(0xd000, 1, b), 2);
    CHECK_INT(b[0], 0xd0); CHECK_INT(b[1], 0x00);
    CHECK_INT(i2ct_reg_bytes(0x12, 0, b), 1);
    CHECK_INT(b[0], 0x12);
}

static void test_watch(void)
{
    i2cw_args_t a;
    char *w0[] = { "i2c_watch", "0", "0x5A" };
    CHECK_INT(parse(&a, 3, w0), 0);
    CHECK_INT(a.has_reg, 0);
    CHECK_INT(a.interval_ms, 50); CHECK_INT(a.seconds, 30); CHECK_INT(a.count, 1);
    char *w1[] = { "i2c_watch", "-w16", "0", "0x5A", "0xd000", "4", "20", "5" };
    CHECK_INT(parse(&a, 8, w1), 0);
    CHECK_INT(a.has_reg, 1); CHECK_INT(a.reg, 0xd000); CHECK_INT(a.reg16, 1);
    CHECK_INT(a.count, 4); CHECK_INT(a.interval_ms, 20); CHECK_INT(a.seconds, 5);
    char *w2[] = { "i2c_watch", "0", "0x5A", "7" };
    CHECK_INT(parse(&a, 4, w2), 0); CHECK_INT(a.reg, 7); CHECK_INT(a.has_reg, 1);
    char *b0[] = { "i2c_watch", "0" };
    CHECK_INT(parse(&a, 2, b0), -EINVAL);
    char *b1[] = { "i2c_watch", "0", "0x5A", "7", "0" };
    CHECK_INT(parse(&a, 5, b1), -EINVAL);
    char *b2[] = { "i2c_watch", "0", "0x5A", "7", "33" };
    CHECK_INT(parse(&a, 5, b2), -EINVAL);
    char *b3[] = { "i2c_watch", "0", "0x5A", "7", "1", "0" };
    CHECK_INT(parse(&a, 6, b3), -EINVAL);
    char *b4[] = { "i2c_watch", "0", "0x5A", "7", "1", "60001" };
    CHECK_INT(parse(&a, 6, b4), -EINVAL);
    char *b5[] = { "i2c_watch", "0", "0x5A", "7", "1", "50", "0" };
    CHECK_INT(parse(&a, 7, b5), -EINVAL);
    char *b6[] = { "i2c_watch", "0", "0x5A", "7", "1", "50", "3601" };
    CHECK_INT(parse(&a, 7, b6), -EINVAL);
    char *b7[] = { "i2c_watch", "0", "0x5A", "7", "1", "50", "5", "9" };
    CHECK_INT(parse(&a, 8, b7), -EINVAL);
    char *b8[] = { "i2c_watch", "-w16", "0", "0x5A" };
    CHECK_INT(parse(&a, 4, b8), -EINVAL);
    char *b9[] = { "i2c_watch", "0", "0x07" };
    CHECK_INT(parse(&a, 3, b9), -EINVAL);
}

int main(void)
{
    test_numbers();
    test_reg_bytes();
    test_watch();
    return t_report("test_i2c_cli");
}
