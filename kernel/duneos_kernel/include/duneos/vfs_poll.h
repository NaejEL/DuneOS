#pragma once

/*
 * poll() as a translation onto select(). The exported select() waits on /dev and
 * /tmp fds and on lwIP sockets together, on the native wait queues; poll() builds the three fd_sets from
 * the pollfd array, waits in select(), and scatters the ready sets back into
 * revents. Concurrent pollers and selectors share the DUNEOS_VFS_WAIT_MAX
 * waiters of vfs_wait.h.
 *
 * Include after lwip/sockets.h on a board that has it: lwIP's pollfd then wins
 * and duneos/poll.h skips its own.
 */

#include <stdbool.h>
#include <sys/select.h>

#define DUNEOS_POLL_NO_PROTOTYPE
#include "duneos/poll.h"

/* Wait used after a select() that failed at once: the caller's timeout, or this
 * when it asked to block for ever, so a "poll() <= 0, go round" loop keeps a
 * cadence instead of starving IDLE (the select failure of ADR 060). */
#define DUNEOS_POLL_FAIL_WAIT_MS 100

typedef struct {
    /* Same contract as POSIX select() with the timeout in ms (<0 = block).
     * Returns the ready count, or -1 with errno; EBADF names a bad fd. */
    int  (*select)(void *ctx, int nfds, fd_set *r, fd_set *w, fd_set *e,
                   int timeout_ms);
    /* The point where a pending stop completes: it does not return then. True
     * when a signal was delivered there instead (POSIX-04): the poll returns
     * -1/EINTR unless a descriptor is ready. */
    bool (*stop_point)(void *ctx);
    void (*wait_ms)(void *ctx, int ms);
    void *ctx;
} duneos_poll_ops_t;

/*
 * Pure translation, no ESP-IDF. Writes every revents and returns the number of
 * entries whose revents is non-zero, or -1 with errno when select() failed for
 * a reason other than a bad fd. stop_point runs before and after the wait.
 */
int duneos_poll_run(struct pollfd *fds, nfds_t nfds, int timeout_ms,
                    const duneos_poll_ops_t *ops);

/* The exported poll(). */
int duneos_poll(struct pollfd *fds, nfds_t nfds, int timeout);
