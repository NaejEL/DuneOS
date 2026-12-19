#include <unistd.h>
#include <fcntl.h>
#include <string.h>
#include <stdio.h>
#include <errno.h>
#include <stdarg.h>
#include <time.h>

extern int usleep(unsigned int usec);

#include <duneos/i2c_ioctl.h>
#include <duneos/bin_args.h>

#include "i2c_cli.h"

static void out(const char *s) { write(STDOUT_FILENO, s, strlen(s)); }
static void outf(const char *fmt, ...)
{
    char buf[160]; va_list ap; va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap); va_end(ap); out(buf);
}

static int xfer(int fd, struct i2c_msg *m, uint32_t n)
{
    struct i2c_rdwr_ioctl_data d = { .msgs = m, .nmsgs = n };
    return ioctl(fd, I2C_RDWR, &d);
}

static void scan(int fd)
{
    int found = 0;
    for (int a = I2C_CLI_ADDR_MIN; a <= I2C_CLI_ADDR_MAX; a++) {
        struct i2c_msg p = { .addr = (uint16_t)a, .flags = 0, .len = 0, .buf = NULL };
        if (xfer(fd, &p, 1) == 0) { outf("0x%02X\r\n", a); found++; }
    }
    outf("found %d device(s)\r\n", found);
}

static int rd_xfer(int fd, const i2c_args_t *a, uint8_t *data)
{
    uint8_t reg[2];
    int rl = i2c_cli_reg_bytes(a->reg, a->reg16, reg);
    struct i2c_msg m[2] = {
        { .addr = a->addr, .flags = 0,        .len = (uint16_t)rl, .buf = reg },
        { .addr = a->addr, .flags = I2C_M_RD, .len = a->count,     .buf = data },
    };
    return xfer(fd, m, 2);
}

static void rd(int fd, const i2c_args_t *a)
{
    uint8_t data[I2C_CLI_MAX_BYTES];
    if (rd_xfer(fd, a, data) != 0) {
        outf("i2c: read 0x%02X failed: %s\r\n", a->addr, strerror(errno));
        return;
    }
    for (int i = 0; i < a->count; i++) outf(i ? " %02X" : "%02X", data[i]);
    out("\r\n");
}

static void wr(int fd, const i2c_args_t *a)
{
    uint8_t buf[2 + I2C_CLI_MAX_BYTES];
    int rl = i2c_cli_reg_bytes(a->reg, a->reg16, buf);
    memcpy(buf + rl, a->data, a->nbytes);
    struct i2c_msg m = { .addr = a->addr, .flags = 0, .len = (uint16_t)(rl + a->nbytes), .buf = buf };
    if (xfer(fd, &m, 1) != 0) {
        outf("i2c: write 0x%02X failed: %s\r\n", a->addr, strerror(errno));
        return;
    }
    outf("wrote %d byte(s) to 0x%02X reg 0x%0*X\r\n", a->nbytes, a->addr, a->reg16 ? 4 : 2, a->reg);
}

static uint32_t now_ms(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (uint32_t)(t.tv_sec * 1000u + (uint32_t)t.tv_nsec / 1000000u);
}

static void watch(int fd, const i2c_args_t *a)
{
    uint8_t data[I2C_CLI_MAX_BYTES], last[I2C_CLI_MAX_BYTES];
    int have_last = 0, was_ack = -1;
    unsigned polls = 0, acks = 0;
    uint32_t t0 = now_ms();
    uint32_t end = a->seconds * 1000u;

    for (;;) {
        uint32_t t = now_ms() - t0;
        if (t >= end) break;
        int ok;
        if (a->has_reg) {
            ok = rd_xfer(fd, a, data) == 0;
        } else {
            struct i2c_msg p = { .addr = a->addr, .flags = 0, .len = 0, .buf = NULL };
            ok = xfer(fd, &p, 1) == 0;
        }
        polls++;
        if (ok) acks++;
        if (ok && a->has_reg) {
            if (was_ack != 1 || !have_last || memcmp(data, last, a->count) != 0) {
                outf("t=%u ACK", (unsigned)t);
                for (int i = 0; i < a->count; i++) outf(" %02X", data[i]);
                out("\r\n");
            }
            memcpy(last, data, a->count);
            have_last = 1;
        } else if (ok != was_ack) {
            outf("t=%u %s\r\n", (unsigned)t, ok ? "ACK" : "NACK");
        }
        was_ack = ok;
        usleep((unsigned)a->interval_ms * 1000u);
    }
    outf("watch: %u poll(s), %u ack(s)\r\n", polls, acks);
}

void app_main(void)
{
    enum { MAXARGV = 8 + I2C_CLI_MAX_BYTES };
    char buf[DUNEOS_EXEC_ARGS_BUF_SIZE];
    char *argv[MAXARGV]; char *cwd;
    int argc = duneos_bin_args(buf, sizeof(buf), &cwd, argv, MAXARGV);
    (void)cwd;

    i2c_args_t a;
    if (i2c_cli_parse(argc, argv, &a) != 0) {
        out(I2C_CLI_USAGE "\r\n");
        return;
    }

    char path[24];
    snprintf(path, sizeof(path), "/dev/i2c-%d", a.bus);
    int fd = open(path, O_RDWR);
    if (fd < 0) {
        outf("i2c: cannot open %s: %s\r\n", path, strerror(errno));
        return;
    }
    if (a.cmd == I2C_CMD_SCAN)      scan(fd);
    else if (a.cmd == I2C_CMD_READ) rd(fd, &a);
    else if (a.cmd == I2C_CMD_WATCH) watch(fd, &a);
    else                            wr(fd, &a);
    close(fd);
}
