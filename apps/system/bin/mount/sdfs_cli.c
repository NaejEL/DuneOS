#include "sdfs_cli.h"

#include <stdbool.h>
#include <stdio.h>
#include <string.h>

#include <duneos/sd_ioctl.h>

#include "sd_msg.h"

#define MOUNT_POINT "/sd"

static int fail(const sdfs_io_t *io, sd_op_t op, int err)
{
    sdctl_info_t info;
    char m[224];
    const sdctl_info_t *ip = io->sdctl(SDCTL_GET_INFO, &info) == 0 ? &info : NULL;
    io->err(sd_message(op, err, ip, m, sizeof m));
    return 1;
}

static int action(const sdfs_io_t *io, unsigned long req, void *arg, sd_op_t op)
{
    int rc = io->sdctl(req, arg);
    return rc == 0 ? 0 : fail(io, op, -rc);
}

static int list_mounts(const sdfs_io_t *io)
{
    char text[768];
    ssize_t n = io->read_mounts(text, sizeof text - 1);
    if (n < 0) {
        io->err("cannot read /proc/mounts");
        return 1;
    }
    text[n] = '\0';

    for (char *line = text; *line;) {
        char *nl = strchr(line, '\n');
        if (nl) *nl = '\0';

        char fs[32], dir[48], type[32], opts[48];
        if (sscanf(line, "%31s %47s %31s %47s", fs, dir, type, opts) == 4) {
            char *comma = strchr(opts, ',');
            if (comma) *comma = '\0';
            char out[192];
            snprintf(out, sizeof out, "%s on %s type %s (%s)", fs, dir, type, opts);
            io->out(out);
        }
        if (!nl) break;
        line = nl + 1;
    }
    return 0;
}

static bool sd_is_mounted(const sdfs_io_t *io)
{
    char text[768];
    ssize_t n = io->read_mounts(text, sizeof text - 1);
    if (n <= 0) return false;
    text[n] = '\0';

    for (char *line = text; *line;) {
        char *nl = strchr(line, '\n');
        if (nl) *nl = '\0';
        char fs[32], dir[48];
        if (sscanf(line, "%31s %47s", fs, dir) == 2 && strcmp(dir, MOUNT_POINT) == 0)
            return true;
        if (!nl) break;
        line = nl + 1;
    }
    return false;
}

int sdfs_mount(const sdfs_io_t *io, int argc, char **argv)
{
    if (argc == 1) return list_mounts(io);
    if (argc != 2 || strcmp(argv[1], MOUNT_POINT) != 0) {
        io->err("usage: mount [/sd]   (only /sd can be mounted)");
        return 1;
    }
    return action(io, SDCTL_REMOUNT, NULL, SD_OP_REMOUNT);
}

int sdfs_umount(const sdfs_io_t *io, int argc, char **argv)
{
    if (argc != 2 || strcmp(argv[1], MOUNT_POINT) != 0) {
        io->err("usage: umount /sd   (only /sd can be unmounted)");
        return 1;
    }
    return action(io, SDCTL_EJECT, NULL, SD_OP_EJECT);
}

int sdfs_mkfs_vfat(const sdfs_io_t *io, int argc, char **argv)
{
    const char *label = NULL;
    const char *device = NULL;
    bool bad = false;

    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "-n") == 0 && i + 1 < argc && !label)
            label = argv[++i];
        else if (!device && argv[i][0] != '-')
            device = argv[i];
        else
            bad = true;
    }
    if (bad || !device) {
        io->err("usage: mkfs.vfat [-n LABEL] " SDFS_DEVICE);
        return 1;
    }
    if (strcmp(device, SDFS_DEVICE) != 0) {
        io->err("only " SDFS_DEVICE " (the SD card) can be formatted");
        return 1;
    }
    if (label && strlen(label) >= SDCTL_LABEL_MAX) {
        io->err("label too long (1-11 characters)");
        return 1;
    }

    if (sd_is_mounted(io)) {
        io->err(SDFS_DEVICE " is mounted on " MOUNT_POINT "; run `umount " MOUNT_POINT "` first");
        return 1;
    }

    char buf[SDCTL_LABEL_MAX];
    if (label) snprintf(buf, sizeof buf, "%s", label);
    return action(io, SDCTL_FORMAT, label ? (void *)buf : NULL, SD_OP_FORMAT);
}
