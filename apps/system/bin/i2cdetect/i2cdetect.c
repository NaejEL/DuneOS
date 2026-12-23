/*
 * i2cdetect — probe the addresses of an I2C bus. The flags and the grid live in
 * i2cdetect_cli.c, which the host suite tests.
 */

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include <duneos/bin_args.h>
#include <duneos/i2c_ioctl.h>

#include "i2cdetect_cli.h"

static void say(const char *line, void *ctx)
{
    (void)ctx;
    write(STDOUT_FILENO, line, strlen(line));
    write(STDOUT_FILENO, "\n", 1);
}

static int probe(void *ctx, int addr)
{
    int fd = *(int *)ctx;
    struct i2c_msg p = { .addr = (uint16_t)addr, .flags = 0, .len = 0, .buf = NULL };
    struct i2c_rdwr_ioctl_data d = { .msgs = &p, .nmsgs = 1 };
    return ioctl(fd, I2C_RDWR, &d) == 0;
}

static void list_buses(void)
{
    for (int b = 0; b < 8; b++) {
        char path[24], line[96];
        snprintf(path, sizeof path, "/dev/i2c-%d", b);
        int fd = open(path, O_RDWR);
        if (fd < 0) continue;
        close(fd);
        snprintf(line, sizeof line, "i2c-%d\ti2c       \tDuneOS I2C adapter\tI2C adapter", b);
        say(line, NULL);
    }
}

void app_main(void)
{
    char buf[DUNEOS_EXEC_ARGS_BUF_SIZE];
    char *argv[8]; char *cwd;
    int argc = duneos_bin_args(buf, sizeof(buf), &cwd, argv, 8);

    i2cdetect_args_t a;
    const char *why;
    int bad = i2cdetect_parse(argc, argv, &a, &why);
    if (bad) {
        if (why && strcmp(why, "usage") != 0) duneos_bin_err("i2cdetect", why);
        if (why) duneos_bin_err("i2cdetect", I2CDETECT_USAGE);
        else duneos_bin_badopt("i2cdetect", (char)bad, I2CDETECT_USAGE);
        duneos_exit(I2CDETECT_EXIT_USAGE);
    }
    if (a.list) {
        list_buses();
        return;
    }

    char path[24];
    snprintf(path, sizeof path, "/dev/i2c-%d", a.bus);
    int fd = open(path, O_RDWR);
    if (fd < 0) {
        char m[64];
        snprintf(m, sizeof m, "cannot open %s: %s", path, strerror(errno));
        duneos_bin_err("i2cdetect", m);
        duneos_exit(I2CDETECT_EXIT_FAIL);
    }
    i2cdetect_grid(probe, &fd, say);
    close(fd);
}
