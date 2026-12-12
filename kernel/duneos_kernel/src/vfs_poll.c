/*
 * poll() on /dev — poll-over-select() shim (SPEC-net-n4).
 *
 * duneos_poll_run() is pure: it takes an injected select() so the
 * pollfd<->fd_set translation is host-unit-testable without ESP-IDF. The
 * device entry point duneos_poll() (compiled only in the ESP-IDF build) binds
 * it to the kernel's real select(), which the esp_vfs bridge routes across
 * /dev fds and lwIP sockets alike.
 */

#include <sys/select.h>   /* fd_set, FD_*, FD_SETSIZE */

#ifdef ESP_PLATFORM
#include <sys/time.h>     /* struct timeval for the device select() wrapper */
#else
#include <poll.h>         /* host: pollfd / POLL / nfds_t from the system */
#endif

#include "duneos/vfs_poll.h"  /* pollfd / POLL / nfds_t when none is in scope */
#include <errno.h>
#include <stddef.h>   /* NULL */

int duneos_poll_run(struct pollfd *fds, nfds_t nfds, int timeout_ms,
                    duneos_poll_selectfn selectfn, void *ctx)
{
    fd_set rfds, wfds, efds;
    FD_ZERO(&rfds);
    FD_ZERO(&wfds);
    FD_ZERO(&efds);

    int maxfd = -1;
    for (nfds_t i = 0; i < nfds; i++) {
        fds[i].revents = 0;
        int fd = fds[i].fd;
        if (fd < 0) continue;                 /* ignored entry, revents stays 0 */
        if (fd >= FD_SETSIZE) {               /* cannot be represented in fd_set */
            fds[i].revents = POLLNVAL;
            continue;
        }
        if (fds[i].events & POLLIN)  FD_SET(fd, &rfds);
        if (fds[i].events & POLLOUT) FD_SET(fd, &wfds);
        FD_SET(fd, &efds);                    /* errors are always reportable */
        if (fd > maxfd) maxfd = fd;
    }

    int sret = selectfn(ctx, maxfd + 1, &rfds, &wfds, &efds, timeout_ms);
    if (sret < 0) {
        if (errno != EBADF) return -1;        /* genuine failure — errno kept */

        /* A bad fd poisoned the whole select; probe each individually so poll()
         * reports POLLNVAL on the offender(s) and leaves the rest at 0, as a
         * native poll() would. */
        for (nfds_t i = 0; i < nfds; i++) {
            int fd = fds[i].fd;
            if (fd < 0 || fd >= FD_SETSIZE || fds[i].revents) continue;
            fd_set probe;
            FD_ZERO(&probe);
            FD_SET(fd, &probe);
            if (selectfn(ctx, fd + 1, &probe, NULL, NULL, 0) < 0 && errno == EBADF)
                fds[i].revents = POLLNVAL;
        }
    } else {
        for (nfds_t i = 0; i < nfds; i++) {
            int fd = fds[i].fd;
            if (fd < 0 || fd >= FD_SETSIZE) continue;
            if (FD_ISSET(fd, &rfds)) fds[i].revents |= POLLIN;
            if (FD_ISSET(fd, &wfds)) fds[i].revents |= POLLOUT;
            if (FD_ISSET(fd, &efds)) fds[i].revents |= POLLERR;
        }
    }

    int count = 0;
    for (nfds_t i = 0; i < nfds; i++)
        if (fds[i].revents) count++;
    return count;
}

#ifdef ESP_PLATFORM
static int poll_select_impl(void *ctx, int nfds, fd_set *readfds,
                            fd_set *writefds, fd_set *exceptfds, int timeout_ms)
{
    (void)ctx;
    struct timeval tv;
    struct timeval *ptv = NULL;
    if (timeout_ms >= 0) {
        tv.tv_sec  = timeout_ms / 1000;
        tv.tv_usec = (timeout_ms % 1000) * 1000;
        ptv = &tv;
    }
    return select(nfds, readfds, writefds, exceptfds, ptv);
}

int duneos_poll(struct pollfd *fds, nfds_t nfds, int timeout)
{
    return duneos_poll_run(fds, nfds, timeout, poll_select_impl, NULL);
}
#endif /* ESP_PLATFORM */
