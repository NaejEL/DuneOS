/*
 * cat — concatenate files to stdout.
 *
 *   cat [FILE...]
 *
 * With no FILE (or "-"), reads stdin. Output streams chunk-by-chunk, so a large
 * file is not bounded by heap (ADR 032).
 */

#include <unistd.h>
#include <fcntl.h>
#include <string.h>
#include <stdio.h>
#include <errno.h>

#include <duneos/bin_args.h>

#define USAGE "usage: cat [FILE...]"

/* 0, -1 when the output is refused, or the errno of a failed read. */
static int cat_fd(int fd)
{
    char buf[256]; int n;
    while ((n = (int)read(fd, buf, sizeof(buf))) > 0) {
        if (write(STDOUT_FILENO, buf, (size_t)n) != n) {
            duneos_bin_err("cat", "write error (output full?)");
            return -1;
        }
    }
    return n < 0 ? errno : 0;
}

static void say(const char *name, int err)
{
    char m[300];
    snprintf(m, sizeof(m), "%s: %s", name, strerror(err));
    duneos_bin_err("cat", m);
}

void app_main(void)
{
    char ab[DUNEOS_EXEC_ARGS_BUF_SIZE];
    char *argv[16]; char *cwd;
    int argc = duneos_bin_args(ab, sizeof(ab), &cwd, argv, 16);

    duneos_opts_t o;
    if (duneos_bin_getopts(argc, argv, "", &o) != 0) { duneos_bin_badopt("cat", o.bad, USAGE); duneos_exit(1); }

    if (o.argi >= argc) { if (cat_fd(STDIN_FILENO) < 0) duneos_exit(1); return; }

    int failed = 0;
    for (int i = o.argi; i < argc; i++) {
        if (strcmp(argv[i], "-") == 0) {
            if (cat_fd(STDIN_FILENO) < 0) duneos_exit(1);
            continue;
        }

        char path[256];
        duneos_bin_resolve(argv[i], cwd, path, sizeof(path));
        int fd = open(path, O_RDONLY);
        if (fd < 0) {
            say(argv[i], errno);
            failed = 1;
            continue;
        }
        int rc = cat_fd(fd);
        close(fd);
        if (rc < 0) duneos_exit(1);
        if (rc > 0) { say(argv[i], rc); failed = 1; }
    }
    if (failed) duneos_exit(1);
}
