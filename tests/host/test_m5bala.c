/*
 * test_m5bala.c — the Balance base protocol (sdk/motor/libm5bala.c), from the
 * shipped source, over a fake SMBus.
 */
#include "duneos/m5bala.h"
#include "tassert.h"

#include <errno.h>
#include <stdint.h>
#include <string.h>

static struct {
    uint8_t  w_addr, w_cmd, w_buf[8];
    int      w_len, w_calls;
    int      w_fail;          /* the first w_fail writes fail with -EIO */
    uint8_t  r_addr, r_cmd;
    int      r_len;
    uint8_t  r_reply[4];
    int      r_rc;
} g;

int smbus_write_i2c_block(int fd, uint8_t addr, uint8_t command, const uint8_t *buf, uint8_t len)
{
    (void)fd;
    g.w_calls++;
    g.w_addr = addr;
    g.w_cmd = command;
    g.w_len = len;
    memcpy(g.w_buf, buf, len);
    if (g.w_calls <= g.w_fail) return -EIO;
    return 0;
}

int smbus_read_i2c_block(int fd, uint8_t addr, uint8_t command, uint8_t *buf, uint8_t len)
{
    (void)fd;
    g.r_addr = addr;
    g.r_cmd = command;
    g.r_len = len;
    if (g.r_rc < 0) return g.r_rc;
    memcpy(buf, g.r_reply, len);
    return len;
}

/* The power chip: one register behind the byte-data calls. */
static struct {
    uint8_t reg, last_w;
    int     reads, writes, rd_fail, wr_fail;
    bool    stuck;                /* a write is acknowledged and changes nothing */
    uint8_t addr, cmd;
} ip;

int smbus_read_byte_data(int fd, uint8_t addr, uint8_t command)
{
    (void)fd;
    ip.addr = addr;
    ip.cmd = command;
    ip.reads++;
    return ip.rd_fail ? ip.rd_fail : ip.reg;
}

int smbus_write_byte_data(int fd, uint8_t addr, uint8_t command, uint8_t value)
{
    (void)fd;
    ip.addr = addr;
    ip.cmd = command;
    ip.writes++;
    ip.last_w = value;
    if (ip.wr_fail) return ip.wr_fail;
    if (!ip.stuck) ip.reg = value;
    return 0;
}

static void reset(void)
{
    memset(&g, 0, sizeof(g));
    memset(&ip, 0, sizeof(ip));
}

static void test_the_write_frame(void)
{
    reset();
    CHECK_INT(m5bala_set_motors(3, 60, -60), 0);
    /* m0 = 60 = 0x003C, m1 = -60 = 0xFFC4, little endian after the register 0x00. */
    CHECK_INT(g.w_addr, 0x56);
    CHECK_INT(g.w_cmd, 0x00);
    CHECK_INT(g.w_len, 4);
    CHECK_INT(g.w_buf[0], 0x3C);
    CHECK_INT(g.w_buf[1], 0x00);
    CHECK_INT(g.w_buf[2], 0xC4);
    CHECK_INT(g.w_buf[3], 0xFF);
}

static void test_the_write_is_clamped(void)
{
    reset();
    CHECK_INT(m5bala_set_motors(3, 1000, -1000), 0);
    /* +255 = 0x00FF, -255 = 0xFF01. */
    CHECK_INT(g.w_buf[0], 0xFF);
    CHECK_INT(g.w_buf[1], 0x00);
    CHECK_INT(g.w_buf[2], 0x01);
    CHECK_INT(g.w_buf[3], 0xFF);
}

static void test_the_counts_read(void)
{
    reset();
    /* e0 = -1500 = 0xFA24, e1 = +1500 = 0x05DC. */
    g.r_reply[0] = 0x24; g.r_reply[1] = 0xFA; g.r_reply[2] = 0xDC; g.r_reply[3] = 0x05;
    int e0 = 0, e1 = 0;
    CHECK_INT(m5bala_read_counts(3, &e0, &e1), 0);
    CHECK_INT(g.r_addr, 0x56);
    CHECK_INT(g.r_cmd, 0x04);
    CHECK_INT(g.r_len, 4);
    CHECK_INT(e0, -1500);
    CHECK_INT(e1, 1500);
}

static void test_an_implausible_reply_is_an_error_and_leaves_the_output(void)
{
    int e0 = 11, e1 = 22;

    reset();
    memset(g.r_reply, 0xFF, 4);
    CHECK_INT(m5bala_read_counts(3, &e0, &e1), -EIO);
    CHECK_INT(e0, 11);
    CHECK_INT(e1, 22);

    /* 3001 = 0x0BB9 is one over the bound, on either channel. */
    reset();
    g.r_reply[0] = 0xB9; g.r_reply[1] = 0x0B;
    CHECK_INT(m5bala_read_counts(3, &e0, &e1), -EIO);
    reset();
    g.r_reply[2] = 0x47; g.r_reply[3] = 0xF4;   /* -3001 = 0xF447 */
    CHECK_INT(m5bala_read_counts(3, &e0, &e1), -EIO);
    CHECK_INT(e0, 11);

    reset();
    g.r_reply[0] = 0xB8; g.r_reply[1] = 0x0B;   /* 3000 is the bound itself: fine */
    CHECK_INT(m5bala_read_counts(3, &e0, &e1), 0);
    CHECK_INT(e0, 3000);
}

static void test_a_bus_error_is_returned(void)
{
    int e0 = 5, e1 = 6;
    reset();
    g.r_rc = -ENXIO;
    CHECK_INT(m5bala_read_counts(3, &e0, &e1), -ENXIO);
    CHECK_INT(e0, 5);
}

static void test_stop_retries_three_times(void)
{
    reset();
    CHECK_INT(m5bala_stop(3), 0);
    CHECK_INT(g.w_calls, 1);
    CHECK_INT(g.w_buf[0] | g.w_buf[1] | g.w_buf[2] | g.w_buf[3], 0);

    reset();
    g.w_fail = 2;
    CHECK_INT(m5bala_stop(3), 0);
    CHECK_INT(g.w_calls, 3);

    reset();
    g.w_fail = 99;
    CHECK_INT(m5bala_stop(3), -EIO);
    CHECK_INT(g.w_calls, 3);
}

static void test_probe_accepts_any_answer_and_reports_silence(void)
{
    reset();
    memset(g.r_reply, 0xFF, 4);
    CHECK_INT(m5bala_probe(3), 0);
    CHECK_INT(g.r_addr, 0x56);
    reset();
    g.r_rc = -ENXIO;
    CHECK_INT(m5bala_probe(3), -ENXIO);
}

/* The constants are recalled, not fetched (see libm5bala.c): the test pins what the code does with
 * them, not that the chip agrees. */
static void test_the_boost_keep_on_changes_only_its_bit_and_reports_the_old_one(void)
{
    reset();
    ip.reg = 0xB5;                                    /* bit 1 clear, others arbitrary */
    CHECK_INT(m5bala_boost_keep_on(3, true), 0);
    CHECK_INT(ip.addr, 0x75);
    CHECK_INT(ip.cmd, 0x00);
    CHECK_INT(ip.reg, 0xB5 | 0x02);
    CHECK_INT(ip.writes, 1);
    CHECK_INT(ip.reads, 2);                            /* the read and the read-back */

    CHECK_INT(m5bala_boost_keep_on(3, true), 1);       /* already on: read only, no write */
    CHECK_INT(ip.writes, 1);

    CHECK_INT(m5bala_boost_keep_on(3, false), 1);      /* put back */
    CHECK_INT(ip.reg, 0xB5);
    CHECK_INT(ip.last_w, 0xB5);
    CHECK_INT(m5bala_boost_keep_on(3, false), 0);
    CHECK_INT(ip.writes, 2);
}

static void test_the_boost_keep_on_checks_by_reading_back_and_reports_bus_errors(void)
{
    reset();
    ip.reg = 0x40;
    ip.stuck = true;
    CHECK_INT(m5bala_boost_keep_on(3, true), -EIO);
    CHECK_INT(ip.writes, 1);

    reset();
    ip.rd_fail = -ENXIO;
    CHECK_INT(m5bala_boost_keep_on(3, true), -ENXIO);
    CHECK_INT(ip.writes, 0);

    reset();
    ip.wr_fail = -EIO;
    CHECK_INT(m5bala_boost_keep_on(3, true), -EIO);
    CHECK_INT(ip.reads, 1);
}

int main(void)
{
    test_the_boost_keep_on_changes_only_its_bit_and_reports_the_old_one();
    test_the_boost_keep_on_checks_by_reading_back_and_reports_bus_errors();
    test_probe_accepts_any_answer_and_reports_silence();
    test_the_write_frame();
    test_the_write_is_clamped();
    test_the_counts_read();
    test_an_implausible_reply_is_an_error_and_leaves_the_output();
    test_a_bus_error_is_returned();
    test_stop_retries_three_times();
    return t_report("test_m5bala");
}
