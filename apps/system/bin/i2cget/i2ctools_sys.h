#pragma once

/* What i2cget, i2cset and i2ctransfer share on the device: /dev/i2c-N, stdout and stderr. */

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include <duneos/bin_args.h>
#include <duneos/i2c_ioctl.h>

#include "i2ctools.h"

static int sys_open_bus(void *ctx, int bus)
{
    char path[24];
    snprintf(path, sizeof path, "/dev/i2c-%d", bus);
    int fd = open(path, O_RDWR);
    if (fd < 0) return -errno;
    *(int *)ctx = fd;
    return 0;
}

static int sys_xfer(void *ctx, struct i2c_msg *msgs, unsigned n)
{
    struct i2c_rdwr_ioctl_data d = { .msgs = msgs, .nmsgs = n };
    return ioctl(*(int *)ctx, I2C_RDWR, &d) == 0 ? 0 : -errno;
}

static void sys_out(void *ctx, const char *text)
{
    (void)ctx;
    write(STDOUT_FILENO, text, strlen(text));
}

static void sys_err(void *ctx, const char *text)
{
    (void)ctx;
    write(STDERR_FILENO, text, strlen(text));
}

#define I2CT_ARGV_MAX 40

/* No command here reads stdin, so the stage-input handling of duneos_bin_args() is code they would
 * only carry: a trailing pipe or `<` word is refused as an argument like any other. */
static int i2ct_args(char *buf, int bufsz, char **argv)
{
    int argc = duneos_bin_args_raw(buf, bufsz, NULL, argv, I2CT_ARGV_MAX);
    if (argc < 0) duneos_bin_args_die(argv[0], "too many arguments");
    return argc;
}
