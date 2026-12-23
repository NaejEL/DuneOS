/*
 * umount /sd — release the SD card so it can be taken out (ADR 055 addendum).
 * The logic is in ../mount/sdfs_cli.c, which the host suite tests.
 */

#define SDFS_TOOL "umount"
#include "../mount/sdfs_bin.h"

void app_main(void)
{
    char ab[DUNEOS_EXEC_ARGS_BUF_SIZE];
    char *argv[8]; char *cwd;
    int argc = duneos_bin_args(ab, sizeof(ab), &cwd, argv, 8);

    int rc = sdfs_umount(&SDFS_IO, argc, argv);
    if (rc != 0) duneos_exit(rc);
}
