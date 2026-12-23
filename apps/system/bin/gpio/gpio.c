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
        gpiochip_info_t info;
        if (ioctl(fd, GPIOCHIP_GET_INFO, &info) == 0)
            outf("%s: %u lines\r\n", info.name, (unsigned)info.lines);
        else { errf("gpio: info failed: %s\r\n", strerror(errno)); rc = 1; }
    } else if (strcmp(argv[1], "get") == 0) {
        if (argc < 3) { duneos_bin_err("gpio", "usage: gpio get <pin>"); rc = 1; goto done; }
        int pin = atoi(argv[2]);
        gpio_req_t req = { .line = (uint8_t)pin, .dir = GPIO_DIR_INPUT };
        ioctl(fd, GPIOCHIP_SET_DIR, &req);
        if (ioctl(fd, GPIOCHIP_GET_VALUE, &req) == 0)
            outf("gpio%d = %d\r\n", pin, (int)req.val);
        else { errf("gpio: get failed: %s\r\n", strerror(errno)); rc = 1; }
    } else if (strcmp(argv[1], "set") == 0) {
        if (argc < 4) { duneos_bin_err("gpio", "usage: gpio set <pin> <0|1>"); rc = 1; goto done; }
        int pin = atoi(argv[2]);
        gpio_req_t req = { .line = (uint8_t)pin, .dir = GPIO_DIR_OUTPUT };
        ioctl(fd, GPIOCHIP_SET_DIR, &req);
        req.val = (uint8_t)(atoi(argv[3]) ? 1 : 0);
        if (ioctl(fd, GPIOCHIP_SET_VALUE, &req) == 0)
            outf("gpio%d <= %d\r\n", pin, (int)req.val);
        else { errf("gpio: set failed: %s\r\n", strerror(errno)); rc = 1; }
    } else if (strcmp(argv[1], "mode") == 0) {
        if (argc < 4) { duneos_bin_err("gpio", "usage: gpio mode <pin> in|out"); rc = 1; goto done; }
        int pin = atoi(argv[2]);
        gpio_req_t req = {
            .line = (uint8_t)pin,
            .dir  = (strcmp(argv[3], "out") == 0) ? GPIO_DIR_OUTPUT : GPIO_DIR_INPUT,
        };
        if (ioctl(fd, GPIOCHIP_SET_DIR, &req) == 0)
            outf("gpio%d mode = %s\r\n", pin, argv[3]);
        else { errf("gpio: mode failed: %s\r\n", strerror(errno)); rc = 1; }
    } else if (strcmp(argv[1], "pull") == 0) {
        if (argc < 4) { duneos_bin_err("gpio", "usage: gpio pull <pin> none|up|down"); rc = 1; goto done; }
        int pin = atoi(argv[2]);
        uint8_t pull = (strcmp(argv[3], "up") == 0)   ? GPIO_PULL_UP :
                       (strcmp(argv[3], "down") == 0) ? GPIO_PULL_DOWN : GPIO_PULL_NONE;
        gpio_req_t req = { .line = (uint8_t)pin, .pull = pull };
        if (ioctl(fd, GPIOCHIP_SET_PULL, &req) == 0)
            outf("gpio%d pull = %s\r\n", pin, argv[3]);
        else { errf("gpio: pull failed: %s\r\n", strerror(errno)); rc = 1; }
    } else {
        errf("gpio: unknown subcommand '%s'\r\n", argv[1]);
        rc = 1;
    }

done:
    close(fd);
    if (rc) duneos_exit(rc);
}
