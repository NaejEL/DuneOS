/*
 * Board check for select() and poll() over a socket. Usage: `run sock_smoke
 * <ipv4> <port>` connects to that host, `run sock_smoke` listens on :5555 and
 * takes one client. Three 5 s select() windows over the input device and the
 * socket together report which one woke ("key", "socket" with the bytes, or
 * "timeout"), then one poll(POLLOUT) on the socket prints its revents. Last, one
 * select() on the socket alone with no timeout: data ends it, and `run -b
 * sock_smoke` followed by `killall sock_smoke` shows a stop reaching an app that
 * is blocked in select() on a socket.
 */

#define _DUNEOS_SOCKET_NEED_SELECT
#include <fcntl.h>
#include <poll.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include <duneos/bin_args.h>
#include "duneos/socket.h"
#include "duneos/wifi.h"

extern void duneos_exit(int code);

#define LISTEN_PORT 5555

static void say(const char *fmt, ...)
{
    char buf[128];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    if (n > 0) write(STDOUT_FILENO, buf, (size_t)n);
}

static int atoi_port(const char *s)
{
    int v = 0;
    for (; *s >= '0' && *s <= '9'; s++) v = v * 10 + (*s - '0');
    return v;
}

static int open_socket(int argc, char **argv)
{
    struct sockaddr_in sa;
    memset(&sa, 0, sizeof(sa));
    sa.sin_family = AF_INET;

    int fd = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (fd < 0) {
        say("sock_smoke: socket() failed\r\n");
        return -1;
    }

    if (argc >= 3) {
        sa.sin_port = htons((uint16_t)atoi_port(argv[2]));
        if (inet_pton(AF_INET, argv[1], &sa.sin_addr) != 1) {
            say("sock_smoke: bad address %s\r\n", argv[1]);
            close(fd);
            return -1;
        }
        say("sock_smoke: connecting to %s:%s\r\n", argv[1], argv[2]);
        if (connect(fd, (struct sockaddr *)&sa, sizeof(sa)) != 0) {
            say("sock_smoke: connect() failed\r\n");
            close(fd);
            return -1;
        }
        return fd;
    }

    sa.sin_port = htons(LISTEN_PORT);
    sa.sin_addr.s_addr = htonl(INADDR_ANY);
    int one = 1;
    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
    if (bind(fd, (struct sockaddr *)&sa, sizeof(sa)) != 0 || listen(fd, 1) != 0) {
        say("sock_smoke: bind/listen on :%d failed\r\n", LISTEN_PORT);
        close(fd);
        return -1;
    }
    say("sock_smoke: listening on :%d, waiting for one client\r\n", LISTEN_PORT);
    int c = accept(fd, NULL, NULL);
    close(fd);
    if (c < 0) say("sock_smoke: accept() failed\r\n");
    return c;
}

void app_main(void)
{
    char abuf[DUNEOS_EXEC_ARGS_BUF_SIZE];
    char *argv[4];
    char *cwd;
    int argc = duneos_bin_args(abuf, sizeof(abuf), &cwd, argv, 4);
    (void)cwd;

    if (duneos_netif_wait_ip(15000) != 0) {
        say("sock_smoke: no network after 15 s: is wpa_supplicant running?\r\n");
        duneos_exit(1);
        return;
    }

    int kfd = open("/dev/input/event0", O_RDONLY);
    if (kfd < 0) {
        say("sock_smoke: cannot open /dev/input/event0\r\n");
        duneos_exit(1);
        return;
    }

    int sfd = open_socket(argc, argv);
    if (sfd < 0) {
        close(kfd);
        duneos_exit(1);
        return;
    }

    int maxfd = (kfd > sfd ? kfd : sfd) + 1;
    say("sock_smoke: 3 x select(key, socket, 5000 ms): press a key or send data\r\n");
    for (int i = 0; i < 3; i++) {
        fd_set rd;
        FD_ZERO(&rd);
        FD_SET(kfd, &rd);
        FD_SET(sfd, &rd);
        struct timeval tv = { .tv_sec = 5, .tv_usec = 0 };
        int r = select(maxfd, &rd, NULL, NULL, &tv);
        if (r < 0) {
            say("sock_smoke: [%d] select() failed\r\n", i);
        } else if (r == 0) {
            say("sock_smoke: [%d] timeout\r\n", i);
        } else {
            if (FD_ISSET(kfd, &rd)) {
                char junk[64];
                read(kfd, junk, sizeof(junk));
                say("sock_smoke: [%d] key\r\n", i);
            }
            if (FD_ISSET(sfd, &rd)) {
                char data[64];
                int n = (int)read(sfd, data, sizeof(data));
                say("sock_smoke: [%d] socket, %d bytes\r\n", i, n);
            }
        }
    }

    struct pollfd pw = { .fd = sfd, .events = POLLOUT, .revents = 0 };
    int pr = poll(&pw, 1, 1000);
    say("sock_smoke: poll(POLLOUT) r=%d revents=0x%x\r\n", pr, (unsigned)pw.revents);

    say("sock_smoke: blocking in select on socket\r\n");
    fd_set only;
    FD_ZERO(&only);
    FD_SET(sfd, &only);
    int r = select(sfd + 1, &only, NULL, NULL, NULL);
    say("sock_smoke: select r=%d\r\n", r);

    close(sfd);
    close(kfd);
    duneos_exit(0);
}
