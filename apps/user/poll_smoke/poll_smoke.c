/*
 * poll_smoke — SPEC-net-n4 AC9 hardware vehicle.
 *
 * Opens /dev/input/event0 and poll()s it for POLLIN in 5 s windows: a
 * keypress (CardPuter) or rotary notch (T-Embed) must wake it with
 * revents & POLLIN and r == 1; an idle window must return 0. A deletable
 * validation app, not part of any image recipe.
 */

#include <unistd.h>
#include <fcntl.h>
#include <stdio.h>

#include <duneos/socket.h>   /* struct pollfd, POLLIN, poll() */

extern void duneos_exit(int code);

void app_main(void)
{
    int fd = open("/dev/input/event0", O_RDONLY);
    if (fd < 0) {
        printf("poll_smoke: cannot open /dev/input/event0\r\n");
        duneos_exit(1);
        return;
    }

    printf("poll_smoke: 3 x poll(POLLIN, 5000ms) — press a key / turn the dial\r\n");
    for (int i = 0; i < 3; i++) {
        struct pollfd pfd = { .fd = fd, .events = POLLIN, .revents = 0 };
        int r = poll(&pfd, 1, 5000);
        if (r < 0) {
            printf("poll_smoke: [%d] poll() error\r\n", i);
        } else if (r == 0) {
            printf("poll_smoke: [%d] timeout (no input)\r\n", i);
        } else {
            printf("poll_smoke: [%d] woke r=%d revents=0x%x%s\r\n",
                   i, r, (unsigned)pfd.revents,
                   (pfd.revents & POLLIN) ? " POLLIN" : "");
            if (pfd.revents & POLLIN) {
                char buf[64];
                read(fd, buf, sizeof(buf));   /* drain so the next poll blocks */
            }
        }
    }

    close(fd);
    duneos_exit(0);
}
