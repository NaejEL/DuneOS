/*
 * i2cget, i2cset and i2ctransfer, from the shipped apps/system/bin/i2cget/i2ctools.c, over a stub
 * of the bus. The messages and the texts are i2c-tools': "Error: Read failed" ends i2cget with
 * status 2, a failed write ends i2cset with 1, and a refused line sends nothing.
 *
 * Upstream: the texts and statuses are those read from i2c-tools 4.4 (Debian 4.4-2, tools/i2cget.c,
 * i2cset.c, i2ctransfer.c, i2cbusses.c): i2cget prints "0x%02x" (or "0x%04x" for a word) and the
 * bytes of a block as "0x.. 0x..", mode i without a length reads 32 bytes, "Error: Read failed"
 * ends i2cget with 2, "Error: Write failed" ends i2cset with 1, "Error: Sending messages failed"
 * ends i2ctransfer with 1. The refusal texts are shorter than upstream's (no usage block, no
 * "faulty argument" line); the README of each command names it.
 */
#include <errno.h>
#include <stdio.h>
#include <string.h>

#include "i2ctools.h"
#include "tassert.h"

#define MAXM 8

typedef struct { uint16_t addr, flags, len; uint8_t data[I2CT_MAX_BYTES]; } seen_t;

static char g_out[512], g_err[512];
static int g_opens, g_xfers, g_open_rc, g_xfer_rc;
static unsigned g_nm;
static seen_t g_seen[MAXM];
static uint8_t g_reply[I2CT_MAX_BYTES];

static int s_open(void *c, int bus) { (void)c; (void)bus; g_opens++; return g_open_rc; }

static int s_xfer(void *c, struct i2c_msg *m, unsigned n)
{
    (void)c;
    g_xfers++;
    g_nm = n;
    for (unsigned i = 0; i < n; i++) {
        g_seen[i].addr = m[i].addr;
        g_seen[i].flags = m[i].flags;
        g_seen[i].len = m[i].len;
        if (m[i].flags & I2C_M_RD) memcpy(m[i].buf, g_reply, m[i].len);
        else memcpy(g_seen[i].data, m[i].buf, m[i].len);
    }
    return g_xfer_rc;
}

static void s_out(void *c, const char *t) { (void)c; strncat(g_out, t, sizeof g_out - strlen(g_out) - 1); }
static void s_err(void *c, const char *t) { (void)c; strncat(g_err, t, sizeof g_err - strlen(g_err) - 1); }

static const i2ct_io_t IO = { s_open, s_xfer, s_out, s_err, NULL };

typedef int (*main_fn)(int, char **, const i2ct_io_t *);

static void reset(void)
{
    g_out[0] = g_err[0] = '\0';
    g_opens = g_xfers = g_open_rc = g_xfer_rc = 0;
    g_nm = 0;
    memset(g_reply, 0, sizeof g_reply);
}

#define RUN(fn, ...) run(fn, (char *[]){ __VA_ARGS__ }, \
                         (int)(sizeof((char *[]){ __VA_ARGS__ }) / sizeof(char *)))

static int run(main_fn fn, char **argv, int argc)
{
    reset();
    return fn(argc, argv, &IO);
}

#define NOTHING_SENT() do { CHECK_INT(g_opens, 0); CHECK_INT(g_xfers, 0); } while (0)

static void test_get_table(void)
{
    CHECK_INT(RUN(i2cget_main, "i2cget", "-y", "0", "0x68", "0x75"), 0);
    CHECK_INT(g_xfers, 1); CHECK_INT(g_nm, 2);
    CHECK_INT(g_seen[0].addr, 0x68); CHECK_INT(g_seen[0].flags, 0);
    CHECK_INT(g_seen[0].len, 1);     CHECK_INT(g_seen[0].data[0], 0x75);
    CHECK_INT(g_seen[1].flags, I2C_M_RD); CHECK_INT(g_seen[1].len, 1);
    CHECK_STR(g_out, "0x00\n");

    char *argv[] = { "i2cget", "-y", "0", "0x68", "0x3b", "i", "6" };
    reset();
    for (int i = 0; i < 6; i++) g_reply[i] = (uint8_t)(i + 1);
    CHECK_INT(i2cget_main(7, argv, &IO), 0);
    CHECK_INT(g_seen[0].data[0], 0x3b);
    CHECK_INT(g_seen[1].len, 6);
    CHECK_STR(g_out, "0x01 0x02 0x03 0x04 0x05 0x06\n");

    CHECK_INT(RUN(i2cget_main, "i2cget", "-y", "0", "0x68", "0", "i"), 0);
    CHECK_INT(g_seen[1].len, 32);
}

static void test_numbers_follow_strtol_base_0(void)
{
    CHECK_INT(RUN(i2cget_main, "i2cget", "-y", "0", "0x68", "010"), 0);
    CHECK_INT(g_seen[0].data[0], 8);
    CHECK_INT(RUN(i2cget_main, "i2cget", "-y", "0", "0x68", "08"), 1);
    CHECK(strstr(g_err, "Invalid data") != NULL);
    NOTHING_SENT();
    CHECK_INT(RUN(i2cget_main, "i2cget", "-y", "0", "0x68", "0"), 0);
    CHECK_INT(g_seen[0].data[0], 0);
}

static void test_transfer_empty_messages(void)
{
    CHECK_INT(RUN(i2ctransfer_main, "i2ctransfer", "-y", "0", "w0@0x29"), 0);
    CHECK_INT(g_nm, 1);
    CHECK_INT(g_seen[0].len, 0);
    CHECK_INT(RUN(i2ctransfer_main, "i2ctransfer", "-y", "0", "r0@0x29"), 1);
    NOTHING_SENT();
}

static void test_get_word_and_flags(void)
{
    char *argv[] = { "i2cget", "-y", "1", "0x55", "0x08", "w" };
    reset();
    g_reply[0] = 0x34; g_reply[1] = 0x12;
    CHECK_INT(i2cget_main(6, argv, &IO), 0);
    CHECK_STR(g_out, "0x1234\n");
    CHECK_INT(g_seen[1].len, 2);

    CHECK_INT(RUN(i2cget_main, "i2cget", "-fy", "0", "0x68", "0x75"), 0);
    CHECK_INT(RUN(i2cget_main, "i2cget", "-y", "-a", "0", "0x03", "0x00"), 0);
    CHECK_INT(g_seen[0].addr, 0x03);
}

static void test_get_failures(void)
{
    char *argv[] = { "i2cget", "-y", "0", "0x3c", "0x00" };
    reset();
    g_xfer_rc = -EIO;
    CHECK_INT(i2cget_main(5, argv, &IO), 2);
    CHECK_STR(g_err, "Error: Read failed\n");
    CHECK_STR(g_out, "");

    reset();
    g_open_rc = -ENOENT;
    CHECK_INT(i2cget_main(5, argv, &IO), 1);
    CHECK(strstr(g_err, "Error: Could not open file `/dev/i2c-0'") != NULL);
}

static void test_get_refused(void)
{
    CHECK_INT(RUN(i2cget_main, "i2cget", "0", "0x68", "0x75"), 1);
    CHECK(strstr(g_err, "use -y") != NULL); NOTHING_SENT();
    CHECK_INT(RUN(i2cget_main, "i2cget", "-y", "0", "0x68", "0x75", "s"), 1);
    CHECK(strstr(g_err, "'s'") != NULL); NOTHING_SENT();
    CHECK_INT(RUN(i2cget_main, "i2cget", "-y", "0", "0x68", "0x75", "bp"), 1);
    CHECK(strstr(g_err, "PEC") != NULL); NOTHING_SENT();
    CHECK_INT(RUN(i2cget_main, "i2cget", "-m", "1", "-y", "0", "0x68"), 1);
    CHECK(strstr(g_err, "-m") != NULL); NOTHING_SENT();
    CHECK_INT(RUN(i2cget_main, "i2cget", "-r", "-y", "0", "0x68"), 1);
    CHECK(strstr(g_err, "-r") != NULL); NOTHING_SENT();
    CHECK_INT(RUN(i2cget_main, "i2cget", "-y", "0", "0x07"), 1);
    CHECK(strstr(g_err, "out of range (0x08-0x77)") != NULL); NOTHING_SENT();
    CHECK_INT(RUN(i2cget_main, "i2cget", "-y", "0", "0x78"), 1); NOTHING_SENT();
    CHECK_INT(RUN(i2cget_main, "i2cget", "-y", "9", "0x68"), 1);
    CHECK(strstr(g_err, "Invalid bus") != NULL); NOTHING_SENT();
    CHECK_INT(RUN(i2cget_main, "i2cget", "-y", "0", "0x68", "0", "i", "33"), 1); NOTHING_SENT();
    CHECK_INT(RUN(i2cget_main, "i2cget", "-y", "0", "0x68", "0", "b", "2"), 1); NOTHING_SENT();
    CHECK_INT(RUN(i2cget_main, "i2cget", "-y", "0"), 1);
    CHECK(strstr(g_err, "usage: i2cget") != NULL); NOTHING_SENT();
}

static void test_set(void)
{
    CHECK_INT(RUN(i2cset_main, "i2cset", "-y", "0", "0x34", "0x10", "0xff"), 0);
    CHECK_INT(g_xfers, 1); CHECK_INT(g_nm, 1);
    CHECK_INT(g_seen[0].addr, 0x34); CHECK_INT(g_seen[0].flags, 0);
    CHECK_INT(g_seen[0].len, 2);
    CHECK_INT(g_seen[0].data[0], 0x10); CHECK_INT(g_seen[0].data[1], 0xff);
    CHECK_STR(g_out, ""); CHECK_STR(g_err, "");

    CHECK_INT(RUN(i2cset_main, "i2cset", "-y", "0", "0x34", "0x10"), 0);
    CHECK_INT(g_seen[0].len, 1);

    CHECK_INT(RUN(i2cset_main, "i2cset", "-y", "0", "0x34", "0x10", "0x1234", "w"), 0);
    CHECK_INT(g_seen[0].len, 3);
    CHECK_INT(g_seen[0].data[1], 0x34); CHECK_INT(g_seen[0].data[2], 0x12);

    CHECK_INT(RUN(i2cset_main, "i2cset", "-y", "0", "0x34", "0x10", "1", "2", "3", "i"), 0);
    CHECK_INT(g_seen[0].len, 4);
    CHECK_INT(g_seen[0].data[3], 3);

    char *argv[] = { "i2cset", "-y", "0", "0x34", "0x10", "0xff" };
    reset();
    g_xfer_rc = -EIO;
    CHECK_INT(i2cset_main(6, argv, &IO), 1);
    CHECK_STR(g_err, "Error: Write failed\n");
}

static void test_set_refused(void)
{
    CHECK_INT(RUN(i2cset_main, "i2cset", "0", "0x34", "0x10", "0xff"), 1);
    CHECK(strstr(g_err, "use -y") != NULL); NOTHING_SENT();
    CHECK_INT(RUN(i2cset_main, "i2cset", "-y", "0", "0x34", "0x10", "0xff", "s"), 1); NOTHING_SENT();
    CHECK_INT(RUN(i2cset_main, "i2cset", "-y", "0", "0x34", "0x10", "0xff", "bp"), 1); NOTHING_SENT();
    CHECK_INT(RUN(i2cset_main, "i2cset", "-m", "0", "-y", "0", "0x34", "0x10"), 1); NOTHING_SENT();
    CHECK_INT(RUN(i2cset_main, "i2cset", "-y", "0", "0x34", "0x10", "256"), 1);
    CHECK(strstr(g_err, "Invalid data") != NULL); NOTHING_SENT();
    CHECK_INT(RUN(i2cset_main, "i2cset", "-y", "0", "0x34", "0x10", "1", "2"), 1); NOTHING_SENT();
    CHECK_INT(RUN(i2cset_main, "i2cset", "-y", "0", "0x34"), 1);
    CHECK(strstr(g_err, "usage: i2cset") != NULL); NOTHING_SENT();
    CHECK_INT(RUN(i2cset_main, "i2cset", "-y", "0", "0x34", "0x10", "1", "c"), 1); NOTHING_SENT();
}

static void test_transfer(void)
{
    CHECK_INT(RUN(i2ctransfer_main, "i2ctransfer", "-y", "0", "w2@0x29", "0x01", "0x0f", "r2"), 0);
    CHECK_INT(g_xfers, 1); CHECK_INT(g_nm, 2);
    CHECK_INT(g_seen[0].addr, 0x29); CHECK_INT(g_seen[0].flags, 0); CHECK_INT(g_seen[0].len, 2);
    CHECK_INT(g_seen[0].data[0], 0x01); CHECK_INT(g_seen[0].data[1], 0x0f);
    CHECK_INT(g_seen[1].addr, 0x29); CHECK_INT(g_seen[1].flags, I2C_M_RD);
    CHECK_INT(g_seen[1].len, 2);
    CHECK_STR(g_out, "0x00 0x00\n");

    CHECK_INT(RUN(i2ctransfer_main, "i2ctransfer", "-y", "0", "w1@0x55", "0x08", "r2"), 0);
    CHECK_INT(g_nm, 2); CHECK_INT(g_seen[1].addr, 0x55);

    CHECK_INT(RUN(i2ctransfer_main, "i2ctransfer", "-y", "0", "r1@0x68"), 0);
    CHECK_INT(g_nm, 1);

    CHECK_INT(RUN(i2ctransfer_main, "i2ctransfer", "-y", "0", "w3@0x50", "0xaa=", "r1"), 0);
    CHECK_INT(g_seen[0].data[0], 0xaa); CHECK_INT(g_seen[0].data[1], 0xaa);
    CHECK_INT(g_seen[0].data[2], 0xaa);

    char *argv[] = { "i2ctransfer", "-y", "0", "w1@0x55", "0x08", "r2" };
    reset();
    g_xfer_rc = -ENXIO;
    CHECK_INT(i2ctransfer_main(6, argv, &IO), 1);
    CHECK(strstr(g_err, "Error: Sending messages failed") != NULL);
}

static void test_transfer_refused(void)
{
    CHECK_INT(RUN(i2ctransfer_main, "i2ctransfer", "0", "r2@0x29"), 1);
    CHECK(strstr(g_err, "use -y") != NULL); NOTHING_SENT();
    CHECK_INT(RUN(i2ctransfer_main, "i2ctransfer", "-y", "0", "w2@0x29", "0x01+", "0x0f"), 1);
    CHECK(strstr(g_err, "'+'") != NULL); NOTHING_SENT();
    CHECK_INT(RUN(i2ctransfer_main, "i2ctransfer", "-y", "0", "w2@0x29", "0x01-", "0x0f"), 1);
    NOTHING_SENT();
    CHECK_INT(RUN(i2ctransfer_main, "i2ctransfer", "-y", "0", "w2@0x29", "0x01p", "0x0f"), 1);
    NOTHING_SENT();
    CHECK_INT(RUN(i2ctransfer_main, "i2ctransfer", "-y", "0", "w2@0x29", "0x01"), 1); NOTHING_SENT();
    CHECK_INT(RUN(i2ctransfer_main, "i2ctransfer", "-y", "0", "w1@0x29", "1", "2"), 1); NOTHING_SENT();
    CHECK_INT(RUN(i2ctransfer_main, "i2ctransfer", "-y", "0", "r2"), 1); NOTHING_SENT();
    CHECK_INT(RUN(i2ctransfer_main, "i2ctransfer", "-y", "0", "x2@0x29"), 1); NOTHING_SENT();
    CHECK_INT(RUN(i2ctransfer_main, "i2ctransfer", "-y", "0", "r33@0x29"), 1); NOTHING_SENT();
    CHECK_INT(RUN(i2ctransfer_main, "i2ctransfer", "-r", "-y", "0", "r1@0x29"), 1); NOTHING_SENT();
    CHECK_INT(RUN(i2ctransfer_main, "i2ctransfer", "-y"), 1);
    CHECK(strstr(g_err, "usage: i2ctransfer") != NULL); NOTHING_SENT();
}

int main(void)
{
    test_get_table();
    test_get_word_and_flags();
    test_numbers_follow_strtol_base_0();
    test_transfer_empty_messages();
    test_get_failures();
    test_get_refused();
    test_set();
    test_set_refused();
    test_transfer();
    test_transfer_refused();
    return t_report("test_i2c_tools");
}
