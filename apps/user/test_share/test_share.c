/*
 * test_share — resolves a shipped data file and prints its first line.
 *
 *   test_share FILE
 *
 * Prints "path: <resolved>" and the first line of the file, exit 0; for a
 * name that is nowhere, "error: -2" and exit 1. Board-run probe for `data:`.
 */

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include <duneos/bin_args.h>
#include <duneos/libdune.h>

extern void duneos_exit(int code);

static void say(const char *s)
{
    (void)!write(STDOUT_FILENO, s, strlen(s));
}

void app_main(void)
{
    char ab[DUNEOS_EXEC_ARGS_BUF_SIZE];
    char *argv[4];
    char *cwd;
    int argc = duneos_bin_args(ab, sizeof(ab), &cwd, argv, 4);
    if (argc < 2) {
        say("usage: test_share FILE\n");
        duneos_exit(2);
        return;
    }

    char path[128];
    int rc = DUNEOS_SHARE_PATH(argv[1], path, sizeof(path));
    char line[160];
    if (rc < 0) {
        snprintf(line, sizeof(line), "error: %d\n", rc);
        say(line);
        duneos_exit(1);
        return;
    }

    snprintf(line, sizeof(line), "path: %s\n", path);
    say(line);

    int fd = open(path, O_RDONLY);
    if (fd < 0) {
        snprintf(line, sizeof(line), "error: %d\n", -errno);
        say(line);
        duneos_exit(1);
        return;
    }
    char buf[96];
    int n = (int)read(fd, buf, sizeof(buf) - 1);
    close(fd);
    if (n < 0) n = 0;
    buf[n] = '\0';
    char *eol = strchr(buf, '\n');
    if (eol) *eol = '\0';
    snprintf(line, sizeof(line), "%s\n", buf);
    say(line);
}
