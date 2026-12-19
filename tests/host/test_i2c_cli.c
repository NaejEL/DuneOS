/*
 * tests/host/test_i2c_cli.c — the `i2c` bin's number and argument parsing,
 * compiled from the shipped apps/system/bin/i2c/i2c_cli.c.
 */
#include <errno.h>
#include <stdint.h>

#include "i2c_cli.h"
#include "tassert.h"

static int parse(i2c_args_t *a, int argc, char **argv) { return i2c_cli_parse(argc, argv, a); }

static void test_numbers(void)
{
    uint32_t v;
    CHECK_INT(i2c_cli_parse_num("0x3c", 255, &v), 0);  CHECK_INT(v, 0x3c);
    CHECK_INT(i2c_cli_parse_num("0X3C", 255, &v), 0);  CHECK_INT(v, 0x3c);
    CHECK_INT(i2c_cli_parse_num("60", 255, &v), 0);    CHECK_INT(v, 60);
    CHECK_INT(i2c_cli_parse_num("0", 255, &v), 0);     CHECK_INT(v, 0);
    CHECK_INT(i2c_cli_parse_num("255", 255, &v), 0);
    CHECK_INT(i2c_cli_parse_num("256", 255, &v), -EINVAL);
    CHECK_INT(i2c_cli_parse_num("0x100", 255, &v), -EINVAL);
    CHECK_INT(i2c_cli_parse_num("0x", 255, &v), -EINVAL);
    CHECK_INT(i2c_cli_parse_num("", 255, &v), -EINVAL);
    CHECK_INT(i2c_cli_parse_num("12z", 255, &v), -EINVAL);
    CHECK_INT(i2c_cli_parse_num("0xg", 255, &v), -EINVAL);
    CHECK_INT(i2c_cli_parse_num("-1", 255, &v), -EINVAL);
    CHECK_INT(i2c_cli_parse_num("99999999999", 255, &v), -EINVAL);
}

static void test_scan(void)
{
    i2c_args_t a;
    char *s0[] = { "i2c", "scan" };
    CHECK_INT(parse(&a, 2, s0), 0);
    CHECK_INT(a.cmd, I2C_CMD_SCAN); CHECK_INT(a.bus, 0);
    char *s1[] = { "i2c", "scan", "1" };
    CHECK_INT(parse(&a, 3, s1), 0); CHECK_INT(a.bus, 1);
    char *s2[] = { "i2c", "scan", "8" };
    CHECK_INT(parse(&a, 3, s2), -EINVAL);
    char *s3[] = { "i2c", "scan", "0", "1" };
    CHECK_INT(parse(&a, 4, s3), -EINVAL);
    CHECK_INT(I2C_CLI_ADDR_MIN, 0x08);
    CHECK_INT(I2C_CLI_ADDR_MAX, 0x77);
}

static void test_read(void)
{
    i2c_args_t a;
    char *r0[] = { "i2c", "read", "0", "0x3c", "0x10" };
    CHECK_INT(parse(&a, 5, r0), 0);
    CHECK_INT(a.cmd, I2C_CMD_READ); CHECK_INT(a.addr, 0x3c); CHECK_INT(a.reg, 0x10); CHECK_INT(a.count, 1);
    char *r1[] = { "i2c", "read", "1", "60", "16", "4" };
    CHECK_INT(parse(&a, 6, r1), 0);
    CHECK_INT(a.bus, 1); CHECK_INT(a.addr, 60); CHECK_INT(a.reg, 16); CHECK_INT(a.count, 4);
    char *r2[] = { "i2c", "read", "0", "0x07", "0" };
    CHECK_INT(parse(&a, 5, r2), -EINVAL);
    char *r3[] = { "i2c", "read", "0", "0x78", "0" };
    CHECK_INT(parse(&a, 5, r3), -EINVAL);
    char *r4[] = { "i2c", "read", "0", "0x77", "256" };
    CHECK_INT(parse(&a, 5, r4), -EINVAL);
    char *r5[] = { "i2c", "read", "0", "0x3c", "0", "0" };
    CHECK_INT(parse(&a, 6, r5), -EINVAL);
    char *r6[] = { "i2c", "read", "0", "0x3c", "0", "33" };
    CHECK_INT(parse(&a, 6, r6), -EINVAL);
    char *r7[] = { "i2c", "read", "0", "0x3c" };
    CHECK_INT(parse(&a, 4, r7), -EINVAL);
}

static void test_write(void)
{
    i2c_args_t a;
    char *w0[] = { "i2c", "write", "0", "0x3c", "0x00", "0xAF", "1" };
    CHECK_INT(parse(&a, 7, w0), 0);
    CHECK_INT(a.cmd, I2C_CMD_WRITE); CHECK_INT(a.reg, 0); CHECK_INT(a.nbytes, 2);
    CHECK_INT(a.data[0], 0xAF); CHECK_INT(a.data[1], 1);
    char *w1[] = { "i2c", "write", "0", "0x3c", "0" };
    CHECK_INT(parse(&a, 5, w1), 0); CHECK_INT(a.nbytes, 0);
    char *w2[] = { "i2c", "write", "0", "0x3c", "0", "256" };
    CHECK_INT(parse(&a, 6, w2), -EINVAL);
    char *w3[] = { "i2c", "write", "0", "0x3c" };
    CHECK_INT(parse(&a, 4, w3), -EINVAL);
}

static void test_usage(void)
{
    i2c_args_t a;
    char *u0[] = { "i2c" };
    CHECK_INT(parse(&a, 1, u0), -EINVAL);
    char *u1[] = { "i2c", "bogus" };
    CHECK_INT(parse(&a, 2, u1), -EINVAL);
}

static void test_reg16(void)
{
    i2c_args_t a;
    uint8_t b[2];
    char *r0[] = { "i2c", "read", "-w16", "0", "0x5A", "0xd000", "4" };
    CHECK_INT(parse(&a, 7, r0), 0);
    CHECK_INT(a.reg16, 1); CHECK_INT(a.reg, 0xd000); CHECK_INT(a.count, 4); CHECK_INT(a.addr, 0x5A);
    char *r1[] = { "i2c", "read", "0", "0x5A", "0x0001", "-w16" };
    CHECK_INT(parse(&a, 6, r1), 0);
    CHECK_INT(a.reg16, 1); CHECK_INT(a.reg, 1); CHECK_INT(a.count, 1);
    char *r2[] = { "i2c", "read", "-w16", "0", "0x5A", "0x10000" };
    CHECK_INT(parse(&a, 6, r2), -EINVAL);
    char *r3[] = { "i2c", "read", "0", "0x5A", "0xd000" };
    CHECK_INT(parse(&a, 5, r3), -EINVAL);
    char *r4[] = { "i2c", "read", "0", "0x5A", "0x0010" };
    CHECK_INT(parse(&a, 5, r4), 0);
    CHECK_INT(a.reg16, 0); CHECK_INT(a.reg, 16);
    char *w0[] = { "i2c", "write", "-w16", "0", "0x5A", "0xd000", "0xAB" };
    CHECK_INT(parse(&a, 7, w0), 0);
    CHECK_INT(a.reg, 0xd000); CHECK_INT(a.nbytes, 1); CHECK_INT(a.data[0], 0xAB);
    char *s0[] = { "i2c", "scan", "-w16" };
    CHECK_INT(parse(&a, 3, s0), -EINVAL);
    CHECK_INT(i2c_cli_reg_bytes(0xd000, 1, b), 2);
    CHECK_INT(b[0], 0xd0); CHECK_INT(b[1], 0x00);
    CHECK_INT(i2c_cli_reg_bytes(0x12, 0, b), 1);
    CHECK_INT(b[0], 0x12);
}

static void test_watch(void)
{
    i2c_args_t a;
    char *w0[] = { "i2c", "watch", "0", "0x5A" };
    CHECK_INT(parse(&a, 4, w0), 0);
    CHECK_INT(a.cmd, I2C_CMD_WATCH); CHECK_INT(a.has_reg, 0);
    CHECK_INT(a.interval_ms, 50); CHECK_INT(a.seconds, 30); CHECK_INT(a.count, 1);
    char *w1[] = { "i2c", "watch", "-w16", "0", "0x5A", "0xd000", "4", "20", "5" };
    CHECK_INT(parse(&a, 9, w1), 0);
    CHECK_INT(a.has_reg, 1); CHECK_INT(a.reg, 0xd000); CHECK_INT(a.reg16, 1);
    CHECK_INT(a.count, 4); CHECK_INT(a.interval_ms, 20); CHECK_INT(a.seconds, 5);
    char *w2[] = { "i2c", "watch", "0", "0x5A", "7" };
    CHECK_INT(parse(&a, 5, w2), 0); CHECK_INT(a.reg, 7); CHECK_INT(a.has_reg, 1);
    char *b0[] = { "i2c", "watch", "0" };
    CHECK_INT(parse(&a, 3, b0), -EINVAL);
    char *b1[] = { "i2c", "watch", "0", "0x5A", "7", "0" };
    CHECK_INT(parse(&a, 6, b1), -EINVAL);
    char *b2[] = { "i2c", "watch", "0", "0x5A", "7", "33" };
    CHECK_INT(parse(&a, 6, b2), -EINVAL);
    char *b3[] = { "i2c", "watch", "0", "0x5A", "7", "1", "0" };
    CHECK_INT(parse(&a, 7, b3), -EINVAL);
    char *b4[] = { "i2c", "watch", "0", "0x5A", "7", "1", "60001" };
    CHECK_INT(parse(&a, 7, b4), -EINVAL);
    char *b5[] = { "i2c", "watch", "0", "0x5A", "7", "1", "50", "0" };
    CHECK_INT(parse(&a, 8, b5), -EINVAL);
    char *b6[] = { "i2c", "watch", "0", "0x5A", "7", "1", "50", "3601" };
    CHECK_INT(parse(&a, 8, b6), -EINVAL);
    char *b7[] = { "i2c", "watch", "0", "0x5A", "7", "1", "50", "5", "9" };
    CHECK_INT(parse(&a, 9, b7), -EINVAL);
    char *b8[] = { "i2c", "watch", "-w16", "0", "0x5A" };
    CHECK_INT(parse(&a, 5, b8), -EINVAL);
    char *b9[] = { "i2c", "watch", "0", "0x07" };
    CHECK_INT(parse(&a, 4, b9), -EINVAL);
}

int main(void)
{
    test_numbers();
    test_scan();
    test_read();
    test_write();
    test_usage();
    test_reg16();
    test_watch();
    return t_report("test_i2c_cli");
}
