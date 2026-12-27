#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <unistd.h>

#include <duneos/bin_args.h>

#include "dmesg_cli.h"

extern int usleep(unsigned int usec);

void app_main(void)
{
    char  ab[DUNEOS_EXEC_ARGS_BUF_SIZE];
    char  msg[96];
    char *argv[8];
    char *cwd;
    int   argc = duneos_bin_args(ab, sizeof(ab), &cwd, argv, 8);

    dmesg_opts_t o;
    if (dmesg_parse(argc, argv, &o, msg, sizeof(msg)) != 0) {
        duneos_bin_err("dmesg", msg);
        duneos_exit(1);
    }

    int fd = open("/dev/kmsg", O_RDONLY | (o.follow ? 0 : O_NONBLOCK));
    if (fd < 0) {
        snprintf(msg, sizeof(msg), "cannot open /dev/kmsg (errno=%d)", errno);
        duneos_bin_err("dmesg", msg);
        duneos_exit(1);
    }

    /* The kernel refuses a read smaller than the record and does not consume it. Worst
     * record: 36 B header + 184 B of control bytes escaped x4 + "\n" + " TAG=x\n" = 784 B. */
    static char rec[784];
    static char line[DMESG_LINE_MAX + 2];
    ssize_t n;
    while ((n = read(fd, rec, sizeof(rec))) > 0) {
        size_t len = dmesg_format(&o, rec, (size_t)n, line, DMESG_LINE_MAX);
        if (len == 0) continue;
        line[len++] = '\r';
        line[len++] = '\n';
        write(STDOUT_FILENO, line, len);
        /* One whole line per write, then ~2 ms so the USB-CDC FIFO drains: a burst overruns
         * TinyUSB's TX and silently drops the tail. */
        usleep(2000);
    }
    close(fd);
}
