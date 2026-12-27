/*
 * lsblk — the disks of the board, as util-linux's: the flash partitions and the SD card, from
 * /sys/block and /proc/mounts. The options and the table are in lsblk_cli.c. The label and the
 * FAT type come from /dev/sdctl, where Linux reads them from the disk itself: no app opens a
 * disk here (ADR 055).
 */

#ifndef _DEFAULT_SOURCE
#define _DEFAULT_SOURCE
#endif

#include <dirent.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include <duneos/bin_args.h>
#include <duneos/sd_ioctl.h>

#include "lsblk_cli.h"

extern int duneos_fs_info(const char *path, uint64_t *total, uint64_t *freeb);

static int read_text(void *ctx, const char *path, char *buf, size_t n)
{
    (void)ctx;
    int fd = open(path, O_RDONLY);
    if (fd < 0) return -1;
    size_t got = 0;
    int    r;
    while (got < n - 1 && (r = (int)read(fd, buf + got, n - 1 - got)) > 0) got += (size_t)r;
    close(fd);
    buf[got] = '\0';
    return (int)got;
}

static int entry(void *ctx, const char *dir, int idx, char *name, size_t n)
{
    (void)ctx;
    DIR *d = opendir(dir);
    if (!d) return 0;
    struct dirent *e;
    while ((e = readdir(d)) != NULL && idx-- > 0) continue;
    if (e) snprintf(name, n, "%s", e->d_name);
    closedir(d);
    return e != NULL;
}

static int space(void *ctx, const char *dir, uint64_t *total, uint64_t *freeb)
{
    (void)ctx;
    return duneos_fs_info(dir, total, freeb) == 0 ? 0 : -1;
}

static void card(void *ctx, unsigned *fat, char *label, size_t n)
{
    (void)ctx;
    sdctl_info_t info;
    int fd = open("/dev/sdctl", O_RDONLY);
    if (fd < 0) return;
    if (ioctl(fd, SDCTL_GET_INFO, &info) == 0) {
        *fat = info.fat_type;
        snprintf(label, n, "%.*s", SDCTL_LABEL_MAX, info.label);
    }
    close(fd);
}

static void out(void *ctx, const char *text)
{
    (void)ctx;
    write(STDOUT_FILENO, text, strlen(text));
}

static void err(void *ctx, const char *msg)
{
    (void)ctx;
    duneos_bin_err("lsblk", msg);
}

void app_main(void)
{
    static const lsblk_env_t env = {
        .read = read_text, .entry = entry, .space = space, .card = card, .out = out, .err = err,
    };
    char  ab[DUNEOS_EXEC_ARGS_BUF_SIZE];
    char *argv[8];
    char *cwd;
    int   argc = duneos_bin_args(ab, sizeof(ab), &cwd, argv, 8);
    int   rc   = lsblk_run(&env, argc, argv);
    if (rc) duneos_exit(rc);
}
