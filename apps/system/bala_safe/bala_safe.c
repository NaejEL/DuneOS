/*
 * bala_safe — zeroes an M5Bala base's motors at boot and exits.
 *
 * The base keeps its last command when nothing talks to it, across a reset of the ESP32,
 * so a reset during a run would leave the wheels turning until someone ran the app
 * again. Started from init.yaml before the launcher with `restart: no`. With no base on
 * the bus it probes once and writes nothing else. It holds only the I2C permission.
 */

#include <fcntl.h>
#include <string.h>
#include <unistd.h>

#include "bala_safe_core.h"

extern void duneos_exit(int code);

static void log_to_klog(const char *line)
{
    int fd = open("/dev/klog", O_WRONLY);
    if (fd < 0) return;
    (void)write(fd, line, strlen(line));
    close(fd);
}

void app_main(void)
{
    int fd = open("/dev/i2c-0", O_RDWR);
    if (fd < 0) duneos_exit(0);
    int rc = bala_safe_run_fd(fd, log_to_klog);
    close(fd);
    duneos_exit(rc);
}
