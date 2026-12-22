#include <unistd.h>
#include <fcntl.h>
#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include <errno.h>
#include <stdarg.h>

#include <duneos/gpio_ioctl.h>
#include <duneos/bin_args.h>

static void out(const char *s)          { write(STDOUT_FILENO, s, strlen(s)); }
static void outf(const char *fmt, ...)
{
    char buf[128]; va_list ap; va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap); va_end(ap); out(buf);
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
    char *argv[8]; char *cwd;
    int argc = duneos_bin_args(buf, sizeof(buf), &cwd, argv, 8);
    (void)cwd;

    if (argc < 2) {
        out("usage: gpio info | get <pin> | set <pin> <0|1> | mode <pin> in|out | pull <pin> none|up|down\r\n");
        return;
    }

    int fd = open("/dev/gpiochip0", O_RDWR);
    if (fd < 0) {
        outf("gpio: cannot open /dev/gpiochip0: %s\r\n", strerror(errno));
        return;
    }

    if (strcmp(argv[1], "info") == 0) {
        struct gpiochip_info info;
        if (ioctl(fd, GPIO_GET_CHIPINFO_IOCTL, &info) == 0)
            outf("%s: %u lines\r\n", info.name, (unsigned)info.lines);
        else
            outf("gpio: info failed: %s\r\n", strerror(errno));
    } else if (strcmp(argv[1], "get") == 0) {
        if (argc < 3) { out("usage: gpio get <pin>\r\n"); goto done; }
        int pin = atoi(argv[2]);
        uint64_t bits = 0;
        int line = request(fd, pin, GPIO_V2_LINE_FLAG_INPUT, 0);
        if (line >= 0 && gpio_v2_get(line, 0, &bits) == 0)
            outf("gpio%d = %d\r\n", pin, (int)(bits & 1));
        else
            outf("gpio: get failed: %s\r\n", strerror(errno));
        if (line >= 0) close(line);
    } else if (strcmp(argv[1], "set") == 0) {
        if (argc < 4) { out("usage: gpio set <pin> <0|1>\r\n"); goto done; }
        int pin = atoi(argv[2]);
        int val = atoi(argv[3]) ? 1 : 0;
        int line = request(fd, pin, GPIO_V2_LINE_FLAG_OUTPUT, (uint64_t)val);
        if (line >= 0)
            outf("gpio%d <= %d\r\n", pin, val);
        else
            outf("gpio: set failed: %s\r\n", strerror(errno));
        if (line >= 0) close(line);
    } else if (strcmp(argv[1], "mode") == 0) {
        if (argc < 4) { out("usage: gpio mode <pin> in|out\r\n"); goto done; }
        int pin = atoi(argv[2]);
        uint64_t dir = (strcmp(argv[3], "out") == 0) ? GPIO_V2_LINE_FLAG_OUTPUT
                                                     : GPIO_V2_LINE_FLAG_INPUT;
        int line = request(fd, pin, dir, 0);
        if (line >= 0)
            outf("gpio%d mode = %s\r\n", pin, argv[3]);
        else
            outf("gpio: mode failed: %s\r\n", strerror(errno));
        if (line >= 0) close(line);
    } else if (strcmp(argv[1], "pull") == 0) {
        if (argc < 4) { out("usage: gpio pull <pin> none|up|down\r\n"); goto done; }
        int pin = atoi(argv[2]);
        uint64_t bias = (strcmp(argv[3], "up") == 0)   ? GPIO_V2_LINE_FLAG_BIAS_PULL_UP :
                        (strcmp(argv[3], "down") == 0) ? GPIO_V2_LINE_FLAG_BIAS_PULL_DOWN
                                                       : GPIO_V2_LINE_FLAG_BIAS_DISABLED;
        int line = request(fd, pin, GPIO_V2_LINE_FLAG_INPUT | bias, 0);
        if (line >= 0)
            outf("gpio%d pull = %s\r\n", pin, argv[3]);
        else
            outf("gpio: pull failed: %s\r\n", strerror(errno));
        if (line >= 0) close(line);
    } else {
        outf("gpio: unknown subcommand '%s'\r\n", argv[1]);
    }

done:
    close(fd);
}
