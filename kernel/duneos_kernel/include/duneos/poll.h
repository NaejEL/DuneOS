#pragma once

/*
 * struct pollfd, the POLL* event bits and poll().
 *
 * poll() waits on /dev, /tmp and socket fds alike, like select(): a /dev node
 * reports POLLIN when it has data and POLLOUT when its driver can write.
 * POLLNVAL marks a closed or invalid fd. A task asked to
 * stop leaves poll() through its normal exit path, exactly as from select().
 *
 * The definitions are skipped when lwIP or another header already supplied
 * them, so this header can be included next to <duneos/socket.h>.
 */

#ifndef POLLIN
struct pollfd {
    int   fd;
    short events;
    short revents;
};

typedef unsigned int nfds_t;

#define POLLIN    0x01
#define POLLOUT   0x04
#define POLLERR   0x08
#define POLLHUP   0x10
#define POLLNVAL  0x20
#endif /* POLLIN */

#ifndef DUNEOS_POLL_NO_PROTOTYPE
int poll(struct pollfd *fds, nfds_t nfds, int timeout);
#endif
