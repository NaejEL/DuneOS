/*
 * Board check for poll() on a /dev node. Three 5 s windows: a key press (or a
 * dial notch) must return 1 with POLLIN, an idle window must return 0. Then one
 * wait with no timeout, so `run -b poll_smoke` followed by `killall poll_smoke`
 * shows a stop reaching an app that is blocked in poll().
 */

#include <fcntl.h>
#include <poll.h>
#include <stdarg.h>
#include <stdio.h>
#include <unistd.h>

extern void duneos_exit(int code);

static void say(const char *fmt, ...)
{
    char buf[128];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    if (n > 0) write(STDOUT_FILENO, buf, (size_t)n);
}

static void drain(int fd)
{
    char buf[64];
    read(fd, buf, sizeof(buf));
}

void app_main(void)
{
    int fd = open("/dev/input/event0", O_RDONLY);
    if (fd < 0) {
        say("poll_smoke: cannot open /dev/input/event0\r\n");
        duneos_exit(1);
        return;
    }

    say("poll_smoke: 3 x poll(POLLIN, 5000 ms): press a key or turn the dial\r\n");
    for (int i = 0; i < 3; i++) {
        struct pollfd pfd = { .fd = fd, .events = POLLIN, .revents = 0 };
        int r = poll(&pfd, 1, 5000);
        if (r < 0) {
            say("poll_smoke: [%d] poll() failed\r\n", i);
        } else if (r == 0) {
            say("poll_smoke: [%d] timeout\r\n", i);
        } else {
            say("poll_smoke: [%d] r=%d revents=0x%x%s\r\n", i, r,
                   (unsigned)pfd.revents, (pfd.revents & POLLIN) ? " POLLIN" : "");
            if (pfd.revents & POLLIN) drain(fd);
        }
    }

    say("poll_smoke: poll(POLLIN, no timeout): input ends it, killall stops it\r\n");
    struct pollfd pfd = { .fd = fd, .events = POLLIN, .revents = 0 };
    int r = poll(&pfd, 1, -1);
    say("poll_smoke: r=%d revents=0x%x\r\n", r, (unsigned)pfd.revents);

    close(fd);
    duneos_exit(0);
}
