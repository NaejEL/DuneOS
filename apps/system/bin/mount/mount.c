/*
 * mount — list the mounts, or bring /sd back (ADR 055 addendum).
 *
 *   mount        one line per mount: <fs> on <dir> type <type> (<options>)
 *   mount /sd    mount the SD card again after `umount /sd`
 *
 * The logic is in sdfs_cli.c, which the host suite tests.
 */

#define SDFS_TOOL "mount"
#include "sdfs_bin.h"

void app_main(void)
{
    char ab[DUNEOS_EXEC_ARGS_BUF_SIZE];
    char *argv[8]; char *cwd;
    int argc = duneos_bin_args(ab, sizeof(ab), &cwd, argv, 8);

    int rc = sdfs_mount(&SDFS_IO, argc, argv);
    if (rc != 0) duneos_exit(rc);
}
