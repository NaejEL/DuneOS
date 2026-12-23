#pragma once

#include <stddef.h>
#include <sys/types.h>

/*
 * `mount`, `umount` and `mkfs.vfat` in the shape Linux gives them, over
 * /dev/sdctl (ADR 055 addendum). The decisions and texts live here so the host
 * suite runs the shipped code (tests/host/test_sd_cli.c); the bins only supply
 * the hooks. Every command returns 0 on success and 1 on any refusal.
 */

#define SDFS_DEVICE "/dev/mmcblk0p1"

typedef struct {
    /* SDCTL_* request on /dev/sdctl: 0, or -errno. */
    int     (*sdctl)(unsigned long req, void *arg);
    /* Up to cap-1 bytes of /proc/mounts, or -errno. */
    ssize_t (*read_mounts)(char *buf, size_t cap);
    void    (*out)(const char *line);          /* one line, no terminator */
    void    (*err)(const char *msg);           /* the hook adds "<tool>: " */
} sdfs_io_t;

int sdfs_mount(const sdfs_io_t *io, int argc, char **argv);
int sdfs_umount(const sdfs_io_t *io, int argc, char **argv);
int sdfs_mkfs_vfat(const sdfs_io_t *io, int argc, char **argv);
