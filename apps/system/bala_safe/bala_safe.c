/*
 * bala_safe — zeroes an M5Bala base's motors at boot and exits.
 *
 * The base keeps its last command when nothing talks to it, across a reset of the ESP32,
 * so a reset during a run would leave the wheels turning until someone ran the app
 * again. The LED bars on that base do the same with their last frame, so on a board that
 * declares them the strip is opened and closed once, which blanks it. Started from
 * init.yaml before the launcher with `restart: no`. With no base on the bus it probes once
 * and writes nothing else. It holds the I2C and GPIO permissions.
 */

#include <errno.h>
#include <fcntl.h>
#include <string.h>
#include <unistd.h>

#include "bala_safe_core.h"
#include "duneos/board.h"

extern void duneos_exit(int code);

static void log_to_klog(const char *line)
{
    int fd = open("/dev/kmsg", O_WRONLY);
    if (fd < 0) return;
    (void)write(fd, line, strlen(line));
    close(fd);
}

#ifdef DUNEOS_LEDSTRIP_DEV
static int blank_strip(void)
{
    int fd = open(DUNEOS_LEDSTRIP_DEV, O_WRONLY);
    if (fd < 0) return -errno;
    close(fd);
    return 0;
}
#define BLANK blank_strip
#else
#define BLANK NULL
#endif

void app_main(void)
{
    int fd = open("/dev/i2c-0", O_RDWR);
    int rc = bala_safe_run_blank(fd, log_to_klog, BLANK);
    if (fd >= 0) close(fd);
    duneos_exit(fd < 0 ? 0 : rc);
}
