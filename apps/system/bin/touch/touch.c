/*
 * touch — create empty files (and open existing ones for a no-op write).
 *
 *   touch FILE...
 *
 * No utime() in the SDK, so an existing file's mtime is not bumped — touch is
 * mainly "create if missing" here.
 */

#include <unistd.h>
#include <fcntl.h>
#include <string.h>
#include <stdio.h>
#include <errno.h>

#include <duneos/bin_args.h>

#define USAGE "usage: touch FILE..."

void app_main(void)
{
    char ab[DUNEOS_EXEC_ARGS_BUF_SIZE];
    char *argv[16]; char *cwd;
    int argc = duneos_bin_args(ab, sizeof(ab), &cwd, argv, 16);

    duneos_opts_t o;
    if (duneos_bin_getopts(argc, argv, "", &o) != 0) { duneos_bin_badopt("touch", o.bad, USAGE); duneos_exit(1); }
    if (o.argi >= argc) { duneos_bin_err("touch", USAGE); duneos_exit(1); }

    int failed = 0;
    for (int i = o.argi; i < argc; i++) {
        char path[256];
        duneos_bin_resolve(argv[i], cwd, path, sizeof(path));
        int fd = open(path, O_WRONLY | O_CREAT, 0644);
        if (fd < 0) { char m[300]; snprintf(m, sizeof(m), "%s: %s", argv[i], strerror(errno)); duneos_bin_err("touch", m); failed = 1; continue; }
        if (close(fd) != 0) {
            char m[300];
            snprintf(m, sizeof(m), "%s: write failed on close: %s", argv[i], strerror(errno));
            duneos_bin_err("touch", m);
            failed = 1;
        }
    }
    if (failed) duneos_exit(1);
}
