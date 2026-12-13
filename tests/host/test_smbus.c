#include "duneos/smbus.h"
#include "duneos/i2c_ioctl.h"
#include "tassert.h"

#include <errno.h>
#include <stdarg.h>
#include <string.h>

#define ADDR 0x55

#define MAX_MSGS 2
static struct {
    int      calls;
    int      fail_errno;
    uint32_t nmsgs;
    uint16_t addr[MAX_MSGS], flags[MAX_MSGS], len[MAX_MSGS];
    uint8_t  data[MAX_MSGS][40];
    uint8_t  reply[8];
} g;

int ioctl(int fd, unsigned long req, ...)
{
    va_list ap;
    va_start(ap, req);
    struct i2c_rdwr_ioctl_data *x = va_arg(ap, struct i2c_rdwr_ioctl_data *);
    va_end(ap);
    (void)fd;
    g.calls++;
    if (req != I2C_RDWR) return -1;
    g.nmsgs = x->nmsgs;
    for (uint32_t i = 0; i < x->nmsgs && i < MAX_MSGS; i++) {
        g.addr[i]  = x->msgs[i].addr;
        g.flags[i] = x->msgs[i].flags;
        g.len[i]   = x->msgs[i].len;
        if (x->msgs[i].flags & I2C_M_RD) {
            memcpy(x->msgs[i].buf, g.reply, x->msgs[i].len);
        } else {
            memcpy(g.data[i], x->msgs[i].buf, x->msgs[i].len);
        }
    }
    if (g.fail_errno) { errno = g.fail_errno; return -1; }
    return 0;
}

static void reset(void)
{
    memset(&g, 0, sizeof(g));
    g.reply[0] = 0x34; g.reply[1] = 0x12; g.reply[2] = 0x56; g.reply[3] = 0x78;
}

static void test_read_word(void)
{
    reset();
    CHECK_INT(smbus_read_word_data(3, ADDR, 0x08), 0x1234);
    CHECK_INT(g.calls, 1);
    CHECK_INT(g.nmsgs, 2);
    CHECK_INT(g.addr[0], ADDR);  CHECK_INT(g.flags[0], 0);
    CHECK_INT(g.len[0], 1);      CHECK_INT(g.data[0][0], 0x08);
    CHECK_INT(g.addr[1], ADDR);  CHECK_INT(g.flags[1], I2C_M_RD);
    CHECK_INT(g.len[1], 2);
}

static void test_read_byte(void)
{
    reset();
    CHECK_INT(smbus_read_byte_data(3, ADDR, 0x61), 0x34);
    CHECK_INT(g.nmsgs, 2);
    CHECK_INT(g.addr[0], ADDR);  CHECK_INT(g.flags[0], 0);
    CHECK_INT(g.len[0], 1);      CHECK_INT(g.data[0][0], 0x61);
    CHECK_INT(g.addr[1], ADDR);  CHECK_INT(g.flags[1], I2C_M_RD);
    CHECK_INT(g.len[1], 1);
}

static void test_read_block(void)
{
    uint8_t out[4] = { 0, 0, 0, 0 };
    reset();
    CHECK_INT(smbus_read_i2c_block(3, ADDR, 0x40, out, 4), 4);
    CHECK_INT(g.nmsgs, 2);
    CHECK_INT(g.addr[0], ADDR);  CHECK_INT(g.flags[0], 0);
    CHECK_INT(g.len[0], 1);      CHECK_INT(g.data[0][0], 0x40);
    CHECK_INT(g.addr[1], ADDR);  CHECK_INT(g.flags[1], I2C_M_RD);
    CHECK_INT(g.len[1], 4);
    CHECK_INT(out[0], 0x34); CHECK_INT(out[1], 0x12);
    CHECK_INT(out[2], 0x56); CHECK_INT(out[3], 0x78);
}

static void test_write_word(void)
{
    reset();
    CHECK_INT(smbus_write_word_data(3, ADDR, 0x00, 0x0090), 0);
    CHECK_INT(g.nmsgs, 1);
    CHECK_INT(g.addr[0], ADDR);  CHECK_INT(g.flags[0], 0);
    CHECK_INT(g.len[0], 3);
    CHECK_INT(g.data[0][0], 0x00);
    CHECK_INT(g.data[0][1], 0x90);
    CHECK_INT(g.data[0][2], 0x00);
}

static void test_write_block(void)
{
    const uint8_t d[2] = { 0x92, 0x9F };
    reset();
    CHECK_INT(smbus_write_i2c_block(3, ADDR, 0x3E, d, 2), 0);
    CHECK_INT(g.nmsgs, 1);
    CHECK_INT(g.addr[0], ADDR);  CHECK_INT(g.flags[0], 0);
    CHECK_INT(g.len[0], 3);
    CHECK_INT(g.data[0][0], 0x3E);
    CHECK_INT(g.data[0][1], 0x92);
    CHECK_INT(g.data[0][2], 0x9F);
}

static void test_errors(void)
{
    const uint8_t d[2] = { 1, 2 };
    uint8_t out[2];
    reset();
    g.fail_errno = ENXIO;
    CHECK_INT(smbus_read_word_data(3, ADDR, 0x08), -ENXIO);
    CHECK_INT(smbus_read_byte_data(3, ADDR, 0x08), -ENXIO);
    CHECK_INT(smbus_read_i2c_block(3, ADDR, 0x40, out, 2), -ENXIO);
    CHECK_INT(smbus_write_word_data(3, ADDR, 0x00, 1), -ENXIO);
    CHECK_INT(smbus_write_i2c_block(3, ADDR, 0x3E, d, 2), -ENXIO);
}

int main(void)
{
    test_read_word();
    test_read_byte();
    test_read_block();
    test_write_word();
    test_write_block();
    test_errors();
    return t_report("test_smbus");
}
