#pragma once

/* What gpioinfo, gpioget and gpioset share on the device: /dev/gpiochipN, stdout and stderr. */

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include <duneos/bin_args.h>
#include <duneos/gpio_ioctl.h>

#include "gpiotools.h"

extern int usleep(unsigned int usec);

static int sys_open_chip(void *ctx, const char *path)
{
    (void)ctx;
    int fd = open(path, O_RDWR);
    return fd < 0 ? -errno : fd;
}

static int sys_chip_info(void *ctx, int chip, struct gpiochip_info *info)
{
    (void)ctx;
    return ioctl(chip, GPIO_GET_CHIPINFO_IOCTL, info);
}

static int sys_line_info(void *ctx, int chip, unsigned offset, struct gpio_v2_line_info *info)
{
    (void)ctx;
    info->offset = offset;
    return ioctl(chip, GPIO_V2_GET_LINEINFO_IOCTL, info);
}

static int sys_request(void *ctx, int chip, const uint32_t *offsets, unsigned n, uint64_t flags,
                       uint64_t values)
{
    int fd = gpio_v2_request_same(chip, offsets, n, flags, values, (const char *)ctx);
    return fd < 0 ? -errno : fd;
}

static int sys_get(void *ctx, int line, uint64_t mask, uint64_t *bits)
{
    (void)ctx;
    return gpio_v2_get(line, mask, bits);
}

static void sys_hold(void *ctx)
{
    (void)ctx;
    for (;;) usleep(200000);
}

static void sys_close(void *ctx, int handle)
{
    (void)ctx;
    close(handle);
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

#define GPIOT_ARGV_MAX 24
#define GPIOT_IO(tool) { sys_open_chip, sys_chip_info, sys_line_info, sys_request, sys_get, \
                         sys_hold, sys_close, sys_out, sys_err, (void *)(tool) }
