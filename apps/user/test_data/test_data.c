/*
 * DATA-01 probe: a counter in /data/test_data/count, incremented on every
 * run. Run it, reboot, run it again: the second count must be one higher.
 */

#include <duneos/libdune.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static void say(const char *line)
{
    write(STDOUT_FILENO, line, strlen(line));
}

void app_main(void)
{
    char path[48];
    char buf[24];

    int rc = duneos_data_path("test_data", "count", path, sizeof(path));
    if (rc != 0) {
        snprintf(buf, sizeof(buf), "%d", -rc);
        say("test_data: no /data (");
        say(buf);
        say(")\r\n");
        duneos_exit(1);
    }

    unsigned long count = 0;
    int fd = open(path, O_RDONLY);
    if (fd >= 0) {
        ssize_t n = read(fd, buf, sizeof(buf) - 1);
        close(fd);
        if (n > 0) {
            buf[n] = '\0';
            count = strtoul(buf, NULL, 10);
        }
    }
    count++;

    fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd < 0) {
        say("test_data: cannot write ");
        say(path);
        say("\r\n");
        duneos_exit(1);
    }
    int len = snprintf(buf, sizeof(buf), "%lu\n", count);
    ssize_t w = write(fd, buf, (size_t)len);
    close(fd);
    if (w != len) {
        say("test_data: short write\r\n");
        duneos_exit(1);
    }

    snprintf(buf, sizeof(buf), "%lu", count);
    say("test_data: count=");
    say(buf);
    say("\r\n");
    duneos_exit(0);
}
