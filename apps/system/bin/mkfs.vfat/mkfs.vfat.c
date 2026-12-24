/*
 * mkfs.vfat [-n LABEL] /dev/mmcblk0p1 — erase and format the SD card (ADR 055
 * addendum). The card must be unmounted first (`umount /sd`), as on Linux; there
 * is no confirmation flag. The logic is in ../mount/sdfs_cli.c, which the host
 * suite tests.
 */

#define SDFS_TOOL "mkfs.vfat"
#include "../mount/sdfs_bin.h"

void app_main(void)
{
    char ab[DUNEOS_EXEC_ARGS_BUF_SIZE];
    char *argv[8]; char *cwd;
    int argc = duneos_bin_args(ab, sizeof(ab), &cwd, argv, 8);

    int rc = sdfs_mkfs_vfat(&SDFS_IO, argc, argv);
    if (rc != 0) duneos_exit(rc);
}
