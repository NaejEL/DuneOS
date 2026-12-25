/*
 * stty — show or change a serial line, with Linux's operands and text. The device is -F,
 * or the shell's console (TTY). A change prints nothing: its reply would travel at a rate
 * the other end may not have yet.
 */

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <termios.h>
#include <unistd.h>

#include <duneos/bin_args.h>

#include "stty_cli.h"

void app_main(void)
{
    char ab[DUNEOS_EXEC_ARGS_BUF_SIZE];
    char *argv[8]; char *cwd;
    int argc = duneos_bin_args(ab, sizeof(ab), &cwd, argv, 8);
    if (argc == 0) {
        duneos_bin_err("stty", "no arguments received \xe2\x80\x94 command not run");
        duneos_exit(1);
    }

    stty_cmd_t cmd;
    char err[96];
    if (stty_parse(argc, argv, &cmd, err, sizeof(err)) != 0) {
        char m[160];
        snprintf(m, sizeof(m), "%s\r\n%s", err, STTY_USAGE);
        duneos_bin_err("stty", m);
        duneos_exit(1);
    }

    const char *dev = cmd.device ? cmd.device : getenv("TTY");
    if (!dev || !*dev) {
        duneos_bin_err("stty", "no terminal here (telnet?); name one with -F DEVICE");
        duneos_exit(1);
    }

    int fd = open(dev, O_RDWR);
    if (fd < 0) {
        char m[160];
        snprintf(m, sizeof(m), "%s: %s", dev, strerror(errno));
        duneos_bin_err("stty", m);
        duneos_exit(1);
    }

    struct termios t;
    if (tcgetattr(fd, &t) != 0) {
        char m[160];
        snprintf(m, sizeof(m), "%s: %s", dev, strerror(errno ? errno : ENOTTY));
        duneos_bin_err("stty", m);
        close(fd);
        duneos_exit(1);
    }

    if (cmd.op == STTY_SHOW || cmd.op == STTY_ALL) {
        char text[640];
        int n = stty_format(&t, cmd.op == STTY_ALL, text, sizeof(text));
        close(fd);
        if (n > 0) write(STDOUT_FILENO, text, (size_t)n);
        return;
    }

    err[0] = '\0';
    if (stty_apply(&t, &cmd, err, sizeof(err)) != 0 || tcsetattr(fd, TCSANOW, &t) != 0) {
        char m[160];
        snprintf(m, sizeof(m), "%s: %s", dev, err[0] ? err : strerror(errno ? errno : EINVAL));
        duneos_bin_err("stty", m);
        close(fd);
        duneos_exit(1);
    }
    close(fd);
}
