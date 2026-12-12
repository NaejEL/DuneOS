/*
 * SPEC-net-n4 AC6 — the pure pollfd<->fd_set translation (duneos_poll_run),
 * exercised with an injected mock select() so it needs no ESP-IDF, no real fds
 * and no sockets. The same -Werror build that gates every host test keeps
 * vfs_poll.c free of any target-only dependency.
 */

#include <poll.h>
#include <sys/select.h>
#include <errno.h>
#include <string.h>

#include "duneos/vfs_poll.h"
#include "tassert.h"

/* ----- mock select() ----------------------------------------------------- */

typedef struct {
    fd_set ready_r, ready_w, ready_e;  /* fds the mock reports ready */
    int    bad_fd;                     /* fd to fail with EBADF, or -1 */
    int    fail_errno;                 /* if nonzero, every call returns -1 */

    /* capture of the most recent call */
    fd_set seen_r, seen_w, seen_e;
    int    seen_has_r, seen_has_w, seen_has_e;
    int    seen_nfds;
    int    seen_timeout;
    int    calls;
} mock_t;

static void mock_reset(mock_t *m)
{
    memset(m, 0, sizeof(*m));
    m->bad_fd = -1;
}

static int mock_select(void *ctx, int nfds, fd_set *r, fd_set *w, fd_set *e,
                       int timeout_ms)
{
    mock_t *m = ctx;
    m->calls++;
    m->seen_nfds    = nfds;
    m->seen_timeout = timeout_ms;
    m->seen_has_r = (r != NULL);
    m->seen_has_w = (w != NULL);
    m->seen_has_e = (e != NULL);
    if (r) m->seen_r = *r;
    if (w) m->seen_w = *w;
    if (e) m->seen_e = *e;

    if (m->fail_errno) { errno = m->fail_errno; return -1; }

    if (m->bad_fd >= 0) {
        if ((r && FD_ISSET(m->bad_fd, r)) ||
            (w && FD_ISSET(m->bad_fd, w)) ||
            (e && FD_ISSET(m->bad_fd, e))) {
            errno = EBADF;
            return -1;
        }
    }

    /* Leave only the fds that are both watched and ready; return the count. */
    int count = 0;
    for (int fd = 0; fd < nfds; fd++) {
        if (r && FD_ISSET(fd, r)) {
            if (FD_ISSET(fd, &m->ready_r)) count++; else FD_CLR(fd, r);
        }
        if (w && FD_ISSET(fd, w)) {
            if (FD_ISSET(fd, &m->ready_w)) count++; else FD_CLR(fd, w);
        }
        if (e && FD_ISSET(fd, e)) {
            if (FD_ISSET(fd, &m->ready_e)) count++; else FD_CLR(fd, e);
        }
    }
    return count;
}

/* ----- tests ------------------------------------------------------------- */

/* AC6: POLLIN->readfds, POLLOUT->writefds, errors watched in exceptfds. */
static void test_build_sets(void)
{
    mock_t m; mock_reset(&m);
    struct pollfd fds[3] = {
        { .fd = 3, .events = POLLIN },
        { .fd = 5, .events = POLLOUT },
        { .fd = 7, .events = POLLERR },   /* output-only: still watched in efds */
    };
    int r = duneos_poll_run(fds, 3, 0, mock_select, &m);

    CHECK_INT(r, 0);                       /* nothing ready */
    CHECK_INT(m.calls, 1);
    CHECK_INT(m.seen_nfds, 8);             /* maxfd(7) + 1 */
    CHECK(FD_ISSET(3, &m.seen_r));
    CHECK(!FD_ISSET(5, &m.seen_r));
    CHECK(FD_ISSET(5, &m.seen_w));
    CHECK(!FD_ISSET(3, &m.seen_w));
    CHECK(FD_ISSET(3, &m.seen_e));         /* every valid fd is watched for errors */
    CHECK(FD_ISSET(5, &m.seen_e));
    CHECK(FD_ISSET(7, &m.seen_e));
}

/* AC6: a ready fd -> the right revents; POLLIN and POLLOUT both. */
static void test_ready_revents(void)
{
    mock_t m; mock_reset(&m);
    FD_SET(3, &m.ready_r);
    FD_SET(5, &m.ready_w);
    struct pollfd fds[3] = {
        { .fd = 3, .events = POLLIN },
        { .fd = 5, .events = POLLOUT },
        { .fd = 6, .events = POLLIN },     /* watched, not ready */
    };
    int r = duneos_poll_run(fds, 3, 100, mock_select, &m);

    CHECK_INT(m.seen_timeout, 100);        /* timeout passed through */
    CHECK_INT(fds[0].revents, POLLIN);
    CHECK_INT(fds[1].revents, POLLOUT);
    CHECK_INT(fds[2].revents, 0);
    CHECK_INT(r, 2);                        /* AC6: count == non-zero-revents entries */
}

/* AC6: POLLERR surfaces when the except bit is ready. */
static void test_error_revents(void)
{
    mock_t m; mock_reset(&m);
    FD_SET(4, &m.ready_e);
    struct pollfd fds[1] = { { .fd = 4, .events = POLLIN } };
    int r = duneos_poll_run(fds, 1, 0, mock_select, &m);

    CHECK_INT(fds[0].revents, POLLERR);
    CHECK_INT(r, 1);
}

/* AC6: nfds == 0 + timeout -> 0 (and the timeout is still honoured). */
static void test_empty_timeout(void)
{
    mock_t m; mock_reset(&m);
    int r = duneos_poll_run(NULL, 0, 250, mock_select, &m);

    CHECK_INT(r, 0);
    CHECK_INT(m.calls, 1);
    CHECK_INT(m.seen_nfds, 0);
    CHECK_INT(m.seen_timeout, 250);
}

/* AC6: an invalid fd -> POLLNVAL (and it counts toward the return). */
static void test_bad_fd_pollnval(void)
{
    mock_t m; mock_reset(&m);
    m.bad_fd = 5;
    FD_SET(3, &m.ready_r);                 /* 3 is genuinely readable */
    struct pollfd fds[2] = {
        { .fd = 3, .events = POLLIN },
        { .fd = 5, .events = POLLIN },     /* the bad one */
    };
    int r = duneos_poll_run(fds, 2, 0, mock_select, &m);

    CHECK_INT(fds[1].revents, POLLNVAL);   /* offender flagged */
    CHECK_INT(fds[0].revents, 0);          /* EBADF poisons the batch; no readiness */
    CHECK_INT(r, 1);                        /* only the POLLNVAL entry is non-zero */
    CHECK(m.calls >= 2);                    /* initial select + per-fd probe */
}

/* fd < 0 entries are ignored (revents 0) and never reach select. */
static void test_negative_fd_ignored(void)
{
    mock_t m; mock_reset(&m);
    FD_SET(2, &m.ready_r);
    struct pollfd fds[2] = {
        { .fd = -1, .events = POLLIN },
        { .fd = 2,  .events = POLLIN },
    };
    int r = duneos_poll_run(fds, 2, 0, mock_select, &m);

    CHECK_INT(fds[0].revents, 0);
    CHECK_INT(fds[1].revents, POLLIN);
    CHECK_INT(r, 1);
}

/* fd >= FD_SETSIZE cannot be represented -> POLLNVAL, without a select call
 * about it (it is not in any set). */
static void test_fd_too_large(void)
{
    mock_t m; mock_reset(&m);
    struct pollfd fds[1] = { { .fd = FD_SETSIZE, .events = POLLIN } };
    int r = duneos_poll_run(fds, 1, 0, mock_select, &m);

    CHECK_INT(fds[0].revents, POLLNVAL);
    CHECK_INT(r, 1);
    CHECK_INT(m.seen_nfds, 0);              /* maxfd stayed -1 */
}

/* A non-EBADF select failure propagates as -1 with revents cleared. */
static void test_select_failure(void)
{
    mock_t m; mock_reset(&m);
    m.fail_errno = EINTR;
    struct pollfd fds[1] = { { .fd = 3, .events = POLLIN } };
    int r = duneos_poll_run(fds, 1, 0, mock_select, &m);

    CHECK_INT(r, -1);
    CHECK_INT(fds[0].revents, 0);
}

int main(void)
{
    test_build_sets();
    test_ready_revents();
    test_error_revents();
    test_empty_timeout();
    test_bad_fd_pollnval();
    test_negative_fd_ignored();
    test_fd_too_large();
    test_select_failure();
    return t_report("test_poll_shim");
}
