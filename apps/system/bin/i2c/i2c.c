#include <unistd.h>
#include <fcntl.h>
#include <string.h>
#include <stdio.h>
#include <errno.h>
#include <stdarg.h>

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

static void rd(int fd, const i2c_args_t *a)
{
    uint8_t reg = a->reg, data[I2C_CLI_MAX_BYTES];
    struct i2c_msg m[2] = {
        { .addr = a->addr, .flags = 0,        .len = 1,        .buf = &reg },
        { .addr = a->addr, .flags = I2C_M_RD, .len = a->count, .buf = data },
    };
    if (xfer(fd, m, 2) != 0) {
        outf("i2c: read 0x%02X failed: %s\r\n", a->addr, strerror(errno));
        return;
    }
    for (int i = 0; i < a->count; i++) outf(i ? " %02X" : "%02X", data[i]);
    out("\r\n");
}

static void wr(int fd, const i2c_args_t *a)
{
    uint8_t buf[1 + I2C_CLI_MAX_BYTES];
    buf[0] = a->reg;
    memcpy(buf + 1, a->data, a->nbytes);
    struct i2c_msg m = { .addr = a->addr, .flags = 0, .len = (uint16_t)(1 + a->nbytes), .buf = buf };
    if (xfer(fd, &m, 1) != 0) {
        outf("i2c: write 0x%02X failed: %s\r\n", a->addr, strerror(errno));
        return;
    }
    outf("wrote %d byte(s) to 0x%02X reg 0x%02X\r\n", a->nbytes, a->addr, a->reg);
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
    else                            wr(fd, &a);
    close(fd);
}
