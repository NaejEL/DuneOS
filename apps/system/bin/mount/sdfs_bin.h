#pragma once

/*
 * The device side of mount, umount and mkfs.vfat: the three hooks sdfs_cli.c asks
 * for, over /dev/sdctl and /proc/mounts. Included by each bin's main file, which
 * defines SDFS_TOOL (its name, for diagnostics) first.
 */

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include <duneos/bin_args.h>
#include <duneos/sd_ioctl.h>

#include "sdfs_cli.h"

extern void duneos_exit(int code);

static int sdfs_sdctl(unsigned long req, void *arg)
{
    int fd = open("/dev/sdctl", O_RDWR);
    if (fd < 0) return -errno;
    int rc = ioctl(fd, req, arg) == 0 ? 0 : -errno;
    close(fd);
    return rc;
}

static ssize_t sdfs_read_mounts(char *buf, size_t cap)
{
    int fd = open("/proc/mounts", O_RDONLY);
    if (fd < 0) return -errno;
    size_t got = 0;
    for (;;) {
        ssize_t n = read(fd, buf + got, cap - got);
        if (n < 0) { int e = errno; close(fd); return -e; }
        if (n == 0) break;
        got += (size_t)n;
        if (got >= cap) break;
    }
    close(fd);
    return (ssize_t)got;
}

static void sdfs_out(const char *line)
{
    write(STDOUT_FILENO, line, strlen(line));
    write(STDOUT_FILENO, "\r\n", 2);
}

static void sdfs_err(const char *msg)
{
    duneos_bin_err(SDFS_TOOL, msg);
}

static const sdfs_io_t SDFS_IO = {
    .sdctl = sdfs_sdctl,
    .read_mounts = sdfs_read_mounts,
    .out = sdfs_out,
    .err = sdfs_err,
};
