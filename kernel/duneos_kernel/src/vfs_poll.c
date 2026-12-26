#include "duneos/vfs_poll.h"
#include "duneos/supervisor_policy.h"

#include <errno.h>
#include <stddef.h>

#if defined(ESP_PLATFORM) || defined(DUNEOS_KERNEL)
#include <sys/time.h>
#include <unistd.h>
#include "duneos/supervisor.h"
#endif

/* True when a signal was delivered there (POSIX-04): the poll ends with EINTR. */
static bool stop_point(const duneos_poll_ops_t *ops)
{
    if (!ops->stop_point) return false;
    int saved = errno;
    bool delivered = ops->stop_point(ops->ctx);
    errno = saved;
    return delivered;
}

static void collect(struct pollfd *fds, nfds_t nfds, const fd_set *r,
                    const fd_set *w, const fd_set *e)
{
    for (nfds_t i = 0; i < nfds; i++) {
        int fd = fds[i].fd;
        if (fd < 0 || fd >= FD_SETSIZE || fds[i].revents) continue;
        if (FD_ISSET(fd, r)) fds[i].revents |= POLLIN;
        if (FD_ISSET(fd, w)) fds[i].revents |= POLLOUT;
        if (FD_ISSET(fd, e)) fds[i].revents |= POLLERR;
    }
}

/* One bad fd fails the whole select() with EBADF; probe each fd alone so only
 * the offender reports POLLNVAL, as a native poll() would. */
static void flag_invalid(struct pollfd *fds, nfds_t nfds,
                         const duneos_poll_ops_t *ops)
{
    for (nfds_t i = 0; i < nfds; i++) {
        int fd = fds[i].fd;
        if (fd < 0 || fd >= FD_SETSIZE || fds[i].revents) continue;
        fd_set probe;
        FD_ZERO(&probe);
        FD_SET(fd, &probe);
        if (ops->select(ops->ctx, fd + 1, &probe, NULL, NULL, 0) < 0 &&
            errno == EBADF)
            fds[i].revents = POLLNVAL;
    }
}

int duneos_poll_run(struct pollfd *fds, nfds_t nfds, int timeout_ms,
                    const duneos_poll_ops_t *ops)
{
    fd_set rfds, wfds, efds;
    FD_ZERO(&rfds);
    FD_ZERO(&wfds);
    FD_ZERO(&efds);

    int maxfd = -1;
    for (nfds_t i = 0; i < nfds; i++) {
        fds[i].revents = 0;
        int fd = fds[i].fd;
        if (fd < 0) continue;
        if (fd >= FD_SETSIZE) {
            fds[i].revents = POLLNVAL;
            continue;
        }
        if (fds[i].events & POLLIN)  FD_SET(fd, &rfds);
        if (fds[i].events & POLLOUT) FD_SET(fd, &wfds);
        FD_SET(fd, &efds);
        if (fd > maxfd) maxfd = fd;
    }

    if (stop_point(ops)) {
        errno = EINTR;
        return -1;
    }
    int sret = ops->select(ops->ctx, maxfd + 1, &rfds, &wfds, &efds, timeout_ms);
    if (sret < 0) {
        if (errno != EBADF) {
            int saved = errno;
            /* EINTR is the wake of a stop or signal, not a refusal: waiting
             * out the timeout here would delay it past the stop grace. */
            if (saved != EINTR && timeout_ms != 0 && ops->wait_ms) {
                int left = timeout_ms < 0 ? DUNEOS_POLL_FAIL_WAIT_MS : timeout_ms;
                while (left > 0) {
                    int slice = left < (int)DUNEOS_STOP_SLICE_MS
                                    ? left : (int)DUNEOS_STOP_SLICE_MS;
                    ops->wait_ms(ops->ctx, slice);
                    left -= slice;
                    if (stop_point(ops)) {
                        errno = EINTR;
                        return -1;
                    }
                }
            }
            errno = saved;
            if (stop_point(ops)) errno = EINTR;
            return -1;
        }
        flag_invalid(fds, nfds, ops);
    } else {
        collect(fds, nfds, &rfds, &wfds, &efds);
    }
    const bool delivered = stop_point(ops);

    int count = 0;
    for (nfds_t i = 0; i < nfds; i++)
        if (fds[i].revents) count++;
    if (delivered && count == 0) {
        errno = EINTR;
        return -1;
    }
    return count;
}

#if defined(ESP_PLATFORM) || defined(DUNEOS_KERNEL)
static int dev_select(void *ctx, int nfds, fd_set *r, fd_set *w, fd_set *e,
                      int timeout_ms)
{
    (void)ctx;
    struct timeval tv;
    struct timeval *ptv = NULL;
    if (timeout_ms >= 0) {
        tv.tv_sec  = timeout_ms / 1000;
        tv.tv_usec = (timeout_ms % 1000) * 1000;
        ptv = &tv;
    }
    return select(nfds, r, w, e, ptv);
}

static bool dev_stop_point(void *ctx)
{
    (void)ctx;
    return duneos_supervisor_signal_point();
}

static void dev_wait_ms(void *ctx, int ms)
{
    (void)ctx;
    usleep((useconds_t)ms * 1000u);
}

int duneos_poll(struct pollfd *fds, nfds_t nfds, int timeout)
{
    static const duneos_poll_ops_t ops = {
        .select = dev_select, .stop_point = dev_stop_point, .wait_ms = dev_wait_ms,
    };
    return duneos_poll_run(fds, nfds, timeout, &ops);
}
#endif /* on a target */
