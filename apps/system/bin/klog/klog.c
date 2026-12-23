#include <unistd.h>
#include <fcntl.h>
#include <string.h>
#include <stdio.h>
#include <errno.h>

extern int usleep(unsigned int usec);

#include <duneos/bin_args.h>

#define USAGE "usage: klog"

void app_main(void)
{
    char ab[DUNEOS_EXEC_ARGS_BUF_SIZE];
    char *argv[4]; char *cwd;
    int argc = duneos_bin_args(ab, sizeof(ab), &cwd, argv, 4);
    duneos_opts_t o;
    if (duneos_bin_getopts(argc, argv, "", &o) != 0) { duneos_bin_badopt("klog", o.bad, USAGE); duneos_exit(1); }
    if (o.argi < argc) { duneos_bin_err("klog", USAGE); duneos_exit(1); }

    int fd = open("/dev/klog", O_RDONLY);
    if (fd < 0) {
        char msg[64];
        snprintf(msg, sizeof(msg), "cannot open /dev/klog (errno=%d)", errno);
        duneos_bin_err("klog", msg);
        duneos_exit(1);
    }

    /* Emit one whole line per write, then pause ~2 ms so the USB-CDC FIFO
     * drains. Bursting the 16 KiB ring byte-by-byte overruns TinyUSB's TX and
     * silently drops the tail — which hid the boot's app-launch logs. */
    char out[160];
    int  pos = 0;
    char buf[128]; ssize_t n;
    while ((n = read(fd, buf, sizeof(buf))) > 0) {
        for (ssize_t i = 0; i < n; i++) {
            char c = buf[i];
            if (c == '\n' || pos >= (int)sizeof(out) - 3) {
                out[pos++] = '\r'; out[pos++] = '\n';
                write(STDOUT_FILENO, out, (size_t)pos);
                pos = 0;
                usleep(2000);
                if (c != '\n') out[pos++] = c;
            } else {
                out[pos++] = c;
            }
        }
    }
    if (pos > 0) write(STDOUT_FILENO, out, (size_t)pos);
    close(fd);
}
