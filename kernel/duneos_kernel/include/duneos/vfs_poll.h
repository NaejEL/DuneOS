#pragma once

/*
 * poll() on /dev — a poll-over-select() shim (SPEC-net-n4).
 *
 * The exported select() already spans /dev fds AND lwIP sockets through the
 * esp_vfs select bridge; poll() reuses it: the pollfd array is translated into
 * the three select() fd_sets, select() waits, and the ready sets are scattered
 * back into each entry's revents. No esp_vfs removal — the native duneos_vfs
 * fd table with real poll wait queues is deferred to after N3.
 *
 * Caveats (documented, not bugs):
 *   - The /dev select bridge models READ-readiness only; a /dev fd never
 *     reports write-readiness, so POLLOUT on a /dev fd is not meaningful (it
 *     mirrors the bridge, which clears writefds). POLLOUT on a socket works as
 *     the old select() export did. POLLERR/POLLHUP surface only for fds whose
 *     backend sets the except bit (sockets); the /dev bridge never does.
 *   - Concurrent pollers share the same DEVFS_MAX_SELECTS=4 bound as select()
 *     (vfs_dev.c): a fifth concurrent /dev poll/select blocks until a slot
 *     frees.
 *
 * This header pulls no socket header of its own (duneos/socket.h redefines the
 * byte-order macros, which clash with picolibc under -Werror; lwIP defines the
 * same pollfd/POLL names). It brings fd_set from <sys/select.h> and defines the
 * minimal pollfd pieces itself only when no socket/poll header is already in
 * scope -- detected via POLLIN. Include it AFTER lwip/sockets.h (WiFi board) or
 * <poll.h> (host) so their definitions win and this one is skipped.
 */

#include <sys/select.h>   /* fd_set, FD_*, FD_SETSIZE */

#ifndef POLLIN
/* No socket/poll header in scope -- define exactly what the shim needs. These
 * match duneos/socket.h and lwIP; defining them here keeps the kernel TU free
 * of socket.h's byte-order macros. */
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

/*
 * Injected select() for the pure shim. Same contract as POSIX select() but the
 * timeout is milliseconds (<0 = block forever). Returns the ready count (>=0),
 * or -1 with errno set; errno == EBADF signals a bad fd somewhere in the set.
 */
typedef int (*duneos_poll_selectfn)(void *ctx, int nfds,
                                    fd_set *readfds, fd_set *writefds,
                                    fd_set *exceptfds, int timeout_ms);

/*
 * Pure poll-over-select translation (no ESP-IDF — host-unit-testable).
 * Writes each entry's revents, returns the number of entries with a non-zero
 * revents, or -1 (errno from selectfn) on a non-EBADF select failure.
 */
int duneos_poll_run(struct pollfd *fds, nfds_t nfds, int timeout_ms,
                    duneos_poll_selectfn selectfn, void *ctx);

/* The exported poll(): duneos_poll_run() over the kernel's select(). */
int duneos_poll(struct pollfd *fds, nfds_t nfds, int timeout);
