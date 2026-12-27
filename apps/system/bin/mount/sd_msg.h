#pragma once

#include <stddef.h>

#include <duneos/sd_ioctl.h>

/* The text for every errno an SDCTL_* request can produce, shared by mount, umount and mkfs.vfat
 * (tests/host/test_sd_cli.c). */

typedef enum {
    SD_OP_OPEN,          /* open("/dev/sdctl") */
    SD_OP_EJECT,
    SD_OP_REMOUNT,
    SD_OP_FORMAT,
} sd_op_t;

/* A sentence for `err` (a positive errno) from `op`. `info` is the last SDCTL_GET_INFO answer, or
 * NULL when there is none. Always returns `buf`. */
const char *sd_message(sd_op_t op, int err, const sdctl_info_t *info, char *buf, size_t cap);
