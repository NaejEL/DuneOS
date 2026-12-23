#include <unistd.h>
#include <fcntl.h>
#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include <errno.h>
#include <stdarg.h>

#include <duneos/gpio_ioctl.h>
#include <duneos/bin_args.h>

#define USAGE "usage: gpio info | get <pin> | set <pin> <0|1> | mode <pin> in|out | pull <pin> none|up|down"

static void out(const char *s)          { write(STDOUT_FILENO, s, strlen(s)); }
static void outf(const char *fmt, ...)
{
    char buf[128]; va_list ap; va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap); va_end(ap); out(buf);
}
static void errf(const char *fmt, ...)
{
    char buf[128]; va_list ap; va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap); va_end(ap); write(STDERR_FILENO, buf, strlen(buf));
}

/* A line request lasts as long as its fd; the pin keeps what it was given after close(). */
static int request(int chip_fd, int pin, uint64_t flags, uint64_t value)
{
    uint32_t offset = (uint32_t)pin;
    return gpio_v2_request(chip_fd, &offset, 1, &flags, value, "gpio");
}

void app_main(void)
{
    char buf[DUNEOS_EXEC_ARGS_BUF_SIZE];
    char *av[8]; char *cwd;
    int argc = duneos_bin_args(buf, sizeof(buf), &cwd, av, 8);
    (void)cwd;

    duneos_opts_t o;
    if (duneos_bin_getopts(argc, av, "", &o) != 0) { duneos_bin_badopt("gpio", o.bad, USAGE); duneos_exit(1); }
    if (argc - o.argi < 1) { duneos_bin_err("gpio", USAGE); duneos_exit(1); }
    char **argv = av + o.argi - 1;
    argc -= o.argi - 1;

    int fd = open("/dev/gpiochip0", O_RDWR);
    if (fd < 0) {
        errf("gpio: cannot open /dev/gpiochip0: %s\r\n", strerror(errno));
        duneos_exit(1);
    }

    int rc = 0;
    if (strcmp(argv[1], "info") == 0) {
        struct gpiochip_info info;
        if (ioctl(fd, GPIO_GET_CHIPINFO_IOCTL, &info) == 0)
            outf("%s: %u lines\r\n", info.name, (unsigned)info.lines);
        else { errf("gpio: info failed: %s\r\n", strerror(errno)); rc = 1; }
    } else if (strcmp(argv[1], "get") == 0) {
        if (argc < 3) { duneos_bin_err("gpio", "usage: gpio get <pin>"); rc = 1; goto done; }
        int pin = atoi(argv[2]);
        uint64_t bits = 0;
        int line = request(fd, pin, GPIO_V2_LINE_FLAG_INPUT, 0);
        if (line >= 0 && gpio_v2_get(line, 0, &bits) == 0)
            outf("gpio%d = %d\r\n", pin, (int)(bits & 1));
        else { errf("gpio: get failed: %s\r\n", strerror(errno)); rc = 1; }
        if (line >= 0) close(line);
    } else if (strcmp(argv[1], "set") == 0) {
        if (argc < 4) { duneos_bin_err("gpio", "usage: gpio set <pin> <0|1>"); rc = 1; goto done; }
        int pin = atoi(argv[2]);
        int val = atoi(argv[3]) ? 1 : 0;
        int line = request(fd, pin, GPIO_V2_LINE_FLAG_OUTPUT, (uint64_t)val);
        if (line >= 0)
            outf("gpio%d <= %d\r\n", pin, val);
        else { errf("gpio: set failed: %s\r\n", strerror(errno)); rc = 1; }
        if (line >= 0) close(line);
    } else if (strcmp(argv[1], "mode") == 0) {
        if (argc < 4) { duneos_bin_err("gpio", "usage: gpio mode <pin> in|out"); rc = 1; goto done; }
        int pin = atoi(argv[2]);
        uint64_t dir = (strcmp(argv[3], "out") == 0) ? GPIO_V2_LINE_FLAG_OUTPUT
                                                     : GPIO_V2_LINE_FLAG_INPUT;
        int line = request(fd, pin, dir, 0);
        if (line >= 0)
            outf("gpio%d mode = %s\r\n", pin, argv[3]);
        else { errf("gpio: mode failed: %s\r\n", strerror(errno)); rc = 1; }
        if (line >= 0) close(line);
    } else if (strcmp(argv[1], "pull") == 0) {
        if (argc < 4) { duneos_bin_err("gpio", "usage: gpio pull <pin> none|up|down"); rc = 1; goto done; }
        int pin = atoi(argv[2]);
        uint64_t bias = (strcmp(argv[3], "up") == 0)   ? GPIO_V2_LINE_FLAG_BIAS_PULL_UP :
                        (strcmp(argv[3], "down") == 0) ? GPIO_V2_LINE_FLAG_BIAS_PULL_DOWN
                                                       : GPIO_V2_LINE_FLAG_BIAS_DISABLED;
        int line = request(fd, pin, GPIO_V2_LINE_FLAG_INPUT | bias, 0);
        if (line >= 0)
            outf("gpio%d pull = %s\r\n", pin, argv[3]);
        else { errf("gpio: pull failed: %s\r\n", strerror(errno)); rc = 1; }
        if (line >= 0) close(line);
    } else {
        errf("gpio: unknown subcommand '%s'\r\n", argv[1]);
        rc = 1;
    }

done:
    close(fd);
    if (rc) duneos_exit(rc);
}
