/*
 * poll() as a translation onto select(): the pollfd <-> fd_set mapping, the
 * stop point around the wait, and the -errno a vfs.h mount reports. The select
 * is injected, so no ESP-IDF and no real fd is involved; vfs_poll.c is compiled
 * from the shipped source.
 */

#include <errno.h>
#include <setjmp.h>
#include <string.h>
#include <sys/select.h>

#include "duneos/supervisor_policy.h"
#include "duneos/vfs_errno.h"
#include "duneos/vfs_poll.h"
#include "tassert.h"

typedef struct {
    fd_set ready_r, ready_w, ready_e;
    int    bad_fd;
    int    fail_errno;

    fd_set seen_r, seen_w, seen_e;
    int    seen_nfds;
    int    seen_timeout;
    int    calls;

    int    stop_calls;
    int    stop_pending;
    int    signal_at;   /* the 1-based stop point that delivers a signal; 0 never */
    int    calls_at_stop[8];
    jmp_buf out;
    int    waited_ms;
    int    waits;
    int    stop_after_ms; /* the stop arrives once this much was waited; 0 never */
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
    if (r) m->seen_r = *r;
    if (w) m->seen_w = *w;
    if (e) m->seen_e = *e;

    if (m->fail_errno) { errno = m->fail_errno; return -1; }
    if (m->bad_fd >= 0 &&
        ((r && FD_ISSET(m->bad_fd, r)) || (w && FD_ISSET(m->bad_fd, w)) ||
         (e && FD_ISSET(m->bad_fd, e)))) {
        errno = EBADF;
        return -1;
    }

    int count = 0;
    for (int fd = 0; fd < nfds; fd++) {
        if (r && FD_ISSET(fd, r)) { if (FD_ISSET(fd, &m->ready_r)) count++; else FD_CLR(fd, r); }
        if (w && FD_ISSET(fd, w)) { if (FD_ISSET(fd, &m->ready_w)) count++; else FD_CLR(fd, w); }
        if (e && FD_ISSET(fd, e)) { if (FD_ISSET(fd, &m->ready_e)) count++; else FD_CLR(fd, e); }
    }
    return count;
}

static bool mock_stop_point(void *ctx)
{
    mock_t *m = ctx;
    if (m->stop_calls < 8) m->calls_at_stop[m->stop_calls] = m->calls;
    m->stop_calls++;
    if (m->stop_pending) longjmp(m->out, 1);
    return m->signal_at == m->stop_calls;
}

static void mock_wait(void *ctx, int ms)
{
    mock_t *m = ctx;
    m->waits++;
    m->waited_ms += ms;
    if (m->stop_after_ms && m->waited_ms >= m->stop_after_ms) m->stop_pending = 1;
}

static duneos_poll_ops_t ops_for(mock_t *m)
{
    duneos_poll_ops_t ops = { .select = mock_select, .stop_point = mock_stop_point,
                              .wait_ms = mock_wait, .ctx = m };
    return ops;
}

static void test_build_sets(void)
{
    mock_t m; mock_reset(&m);
    duneos_poll_ops_t ops = ops_for(&m);
    struct pollfd fds[3] = {
        { .fd = 3, .events = POLLIN },
        { .fd = 5, .events = POLLOUT },
        { .fd = 7, .events = POLLERR },
    };
    int r = duneos_poll_run(fds, 3, 0, &ops);

    CHECK_INT(r, 0);
    CHECK_INT(m.calls, 1);
    CHECK_INT(m.seen_nfds, 8);
    CHECK(FD_ISSET(3, &m.seen_r));
    CHECK(!FD_ISSET(5, &m.seen_r));
    CHECK(FD_ISSET(5, &m.seen_w));
    CHECK(!FD_ISSET(3, &m.seen_w));
    CHECK(FD_ISSET(3, &m.seen_e));
    CHECK(FD_ISSET(7, &m.seen_e));
}

static void test_ready_revents_and_count(void)
{
    mock_t m; mock_reset(&m);
    duneos_poll_ops_t ops = ops_for(&m);
    FD_SET(3, &m.ready_r);
    FD_SET(5, &m.ready_w);
    struct pollfd fds[3] = {
        { .fd = 3, .events = POLLIN },
        { .fd = 5, .events = POLLOUT },
        { .fd = 6, .events = POLLIN },
    };
    int r = duneos_poll_run(fds, 3, 100, &ops);

    CHECK_INT(m.seen_timeout, 100);
    CHECK_INT(fds[0].revents, POLLIN);
    CHECK_INT(fds[1].revents, POLLOUT);
    CHECK_INT(fds[2].revents, 0);
    CHECK_INT(r, 2);
}

static void test_events_not_asked_for_are_not_reported(void)
{
    mock_t m; mock_reset(&m);
    duneos_poll_ops_t ops = ops_for(&m);
    FD_SET(4, &m.ready_w);
    struct pollfd fds[1] = { { .fd = 4, .events = POLLIN } };
    int r = duneos_poll_run(fds, 1, 0, &ops);

    CHECK_INT(fds[0].revents, 0);
    CHECK_INT(r, 0);
}

static void test_error_revents(void)
{
    mock_t m; mock_reset(&m);
    duneos_poll_ops_t ops = ops_for(&m);
    FD_SET(4, &m.ready_e);
    struct pollfd fds[1] = { { .fd = 4, .events = POLLIN } };

    CHECK_INT(duneos_poll_run(fds, 1, 0, &ops), 1);
    CHECK_INT(fds[0].revents, POLLERR);
}

static void test_timeout_with_no_fds(void)
{
    mock_t m; mock_reset(&m);
    duneos_poll_ops_t ops = ops_for(&m);

    CHECK_INT(duneos_poll_run(NULL, 0, 250, &ops), 0);
    CHECK_INT(m.calls, 1);
    CHECK_INT(m.seen_nfds, 0);
    CHECK_INT(m.seen_timeout, 250);
}

static void test_timeout_expires_on_idle_dev_fd(void)
{
    mock_t m; mock_reset(&m);
    duneos_poll_ops_t ops = ops_for(&m);
    struct pollfd fds[1] = { { .fd = 9, .events = POLLIN, .revents = POLLIN } };

    CHECK_INT(duneos_poll_run(fds, 1, 5000, &ops), 0);
    CHECK_INT(fds[0].revents, 0);
    CHECK_INT(m.seen_timeout, 5000);
}

static void test_bad_fd_is_pollnval(void)
{
    mock_t m; mock_reset(&m);
    duneos_poll_ops_t ops = ops_for(&m);
    m.bad_fd = 5;
    FD_SET(3, &m.ready_r);
    struct pollfd fds[2] = {
        { .fd = 3, .events = POLLIN },
        { .fd = 5, .events = POLLIN },
    };
    int r = duneos_poll_run(fds, 2, 0, &ops);

    CHECK_INT(fds[1].revents, POLLNVAL);
    CHECK_INT(fds[0].revents, 0);
    CHECK_INT(r, 1);
    CHECK(m.calls >= 2);
}

static void test_negative_fd_is_ignored(void)
{
    mock_t m; mock_reset(&m);
    duneos_poll_ops_t ops = ops_for(&m);
    FD_SET(2, &m.ready_r);
    struct pollfd fds[2] = { { .fd = -1, .events = POLLIN }, { .fd = 2, .events = POLLIN } };

    CHECK_INT(duneos_poll_run(fds, 2, 0, &ops), 1);
    CHECK_INT(fds[0].revents, 0);
    CHECK_INT(fds[1].revents, POLLIN);
}

static void test_fd_beyond_the_set_is_pollnval(void)
{
    mock_t m; mock_reset(&m);
    duneos_poll_ops_t ops = ops_for(&m);
    struct pollfd fds[1] = { { .fd = FD_SETSIZE, .events = POLLIN } };

    CHECK_INT(duneos_poll_run(fds, 1, 0, &ops), 1);
    CHECK_INT(fds[0].revents, POLLNVAL);
    CHECK_INT(m.seen_nfds, 0);
}

static void test_select_failure_waits_out_the_timeout(void)
{
    mock_t m; mock_reset(&m);
    duneos_poll_ops_t ops = ops_for(&m);
    m.fail_errno = ENOMEM;
    struct pollfd fds[1] = { { .fd = 3, .events = POLLIN } };

    errno = 0;
    CHECK_INT(duneos_poll_run(fds, 1, 700, &ops), -1);
    CHECK_INT(errno, ENOMEM);
    CHECK_INT(fds[0].revents, 0);
    CHECK_INT(m.waited_ms, 700);
}

static void test_select_failure_without_timeout_still_yields(void)
{
    mock_t m; mock_reset(&m);
    duneos_poll_ops_t ops = ops_for(&m);
    m.fail_errno = ENOMEM;
    struct pollfd fds[1] = { { .fd = 3, .events = POLLIN } };

    CHECK_INT(duneos_poll_run(fds, 1, -1, &ops), -1);
    CHECK_INT(m.waited_ms, DUNEOS_POLL_FAIL_WAIT_MS);
}

static void test_select_failure_with_zero_timeout_does_not_wait(void)
{
    mock_t m; mock_reset(&m);
    duneos_poll_ops_t ops = ops_for(&m);
    m.fail_errno = ENOMEM;
    struct pollfd fds[1] = { { .fd = 3, .events = POLLIN } };

    CHECK_INT(duneos_poll_run(fds, 1, 0, &ops), -1);
    CHECK_INT(m.waits, 0);
}

static void test_stop_point_brackets_the_wait(void)
{
    mock_t m; mock_reset(&m);
    duneos_poll_ops_t ops = ops_for(&m);
    FD_SET(3, &m.ready_r);
    struct pollfd fds[1] = { { .fd = 3, .events = POLLIN } };

    CHECK_INT(duneos_poll_run(fds, 1, 0, &ops), 1);
    CHECK_INT(m.stop_calls, 2);
    CHECK_INT(m.calls_at_stop[0], 0);
    CHECK_INT(m.calls_at_stop[1], 1);
}

static void test_stop_pending_leaves_before_waiting(void)
{
    mock_t m; mock_reset(&m);
    duneos_poll_ops_t ops = ops_for(&m);
    m.stop_pending = 1;
    struct pollfd fds[1] = { { .fd = 3, .events = POLLIN } };
    int left = 0;

    if (setjmp(m.out) == 0)
        duneos_poll_run(fds, 1, -1, &ops);
    else
        left = 1;

    CHECK_INT(left, 1);
    CHECK_INT(m.calls, 0);
}

/* POSIX-04: a handler ran at a safe point instead of the app leaving. */
static void test_a_signal_before_the_wait_is_eintr_with_no_select(void)
{
    mock_t m; mock_reset(&m);
    duneos_poll_ops_t ops = ops_for(&m);
    m.signal_at = 1;
    struct pollfd fds[1] = { { .fd = 3, .events = POLLIN } };

    CHECK_INT(duneos_poll_run(fds, 1, -1, &ops), -1);
    CHECK_INT(errno, EINTR);
    CHECK_INT(m.calls, 0);
}

static void test_a_signal_after_the_wait_is_eintr_when_nothing_is_ready(void)
{
    mock_t m; mock_reset(&m);
    duneos_poll_ops_t ops = ops_for(&m);
    struct pollfd fds[1] = { { .fd = 3, .events = POLLIN } };
    m.signal_at = 2;

    errno = 0;
    CHECK_INT(duneos_poll_run(fds, 1, 0, &ops), -1);
    CHECK_INT(errno, EINTR);
    CHECK_INT(m.calls, 1);
}

static void test_a_signal_after_the_wait_keeps_the_ready_descriptors(void)
{
    mock_t m; mock_reset(&m);
    duneos_poll_ops_t ops = ops_for(&m);
    FD_SET(3, &m.ready_r);
    struct pollfd fds[1] = { { .fd = 3, .events = POLLIN } };
    m.signal_at = 2;

    CHECK_INT(duneos_poll_run(fds, 1, 0, &ops), 1);
    CHECK(fds[0].revents & POLLIN);
}

static int stopping_select(void *ctx, int nfds, fd_set *r, fd_set *w, fd_set *e,
                           int timeout_ms)
{
    mock_t *m = ctx;
    m->stop_pending = 1;   /* a stop arrived while the task was blocked */
    return mock_select(ctx, nfds, r, w, e, timeout_ms);
}

static void test_stop_while_blocked_leaves_at_the_safe_point_after_the_wait(void)
{
    mock_t m; mock_reset(&m);
    duneos_poll_ops_t ops = ops_for(&m);
    ops.select = stopping_select;
    FD_SET(3, &m.ready_r);
    struct pollfd fds[1] = { { .fd = 3, .events = POLLIN } };
    int returned = 0, left = 0;

    if (setjmp(m.out) == 0) {
        duneos_poll_run(fds, 1, -1, &ops);
        returned = 1;
    } else {
        left = 1;
    }

    CHECK_INT(left, 1);
    CHECK_INT(returned, 0);
    CHECK_INT(m.calls, 1);
    CHECK_INT(m.stop_calls, 2);
}

static void test_stop_after_a_failed_select_leaves_too(void)
{
    mock_t m; mock_reset(&m);
    duneos_poll_ops_t ops = ops_for(&m);
    ops.select = stopping_select;
    m.fail_errno = ENOMEM;
    struct pollfd fds[1] = { { .fd = 3, .events = POLLIN } };
    int left = 0;

    if (setjmp(m.out) == 0)
        duneos_poll_run(fds, 1, 50, &ops);
    else
        left = 1;

    CHECK_INT(left, 1);
}

static void test_select_failure_waits_out_the_timeout_in_slices(void)
{
    mock_t m; mock_reset(&m);
    duneos_poll_ops_t ops = ops_for(&m);
    m.fail_errno = ENOMEM;
    struct pollfd fds[1] = { { .fd = 3, .events = POLLIN } };

    CHECK_INT(duneos_poll_run(fds, 1, 5000, &ops), -1);
    CHECK_INT(m.waited_ms, 5000);
    CHECK_INT(m.waits, 5000 / (int)DUNEOS_STOP_SLICE_MS);
}

/* D2: the wake of a stop is EINTR; it must not be followed by the cadence wait. */
static void test_eintr_with_a_stop_pending_reaches_the_stop_point_without_waiting(void)
{
    mock_t m; mock_reset(&m);
    duneos_poll_ops_t ops = ops_for(&m);
    ops.select = stopping_select;
    m.fail_errno = EINTR;
    struct pollfd fds[1] = { { .fd = 3, .events = POLLIN } };
    int left = 0;

    if (setjmp(m.out) == 0)
        duneos_poll_run(fds, 1, 5000, &ops);
    else
        left = 1;

    CHECK_INT(left, 1);
    CHECK(m.waited_ms <= (int)DUNEOS_STOP_SLICE_MS);
}

static void test_eintr_without_a_stop_returns_at_once(void)
{
    mock_t m; mock_reset(&m);
    duneos_poll_ops_t ops = ops_for(&m);
    m.fail_errno = EINTR;
    struct pollfd fds[1] = { { .fd = 3, .events = POLLIN } };

    errno = 0;
    CHECK_INT(duneos_poll_run(fds, 1, 5000, &ops), -1);
    CHECK_INT(errno, EINTR);
    CHECK_INT(m.waited_ms, 0);
}

static void test_a_stop_during_the_failure_cadence_is_reached_within_one_slice(void)
{
    mock_t m; mock_reset(&m);
    duneos_poll_ops_t ops = ops_for(&m);
    m.fail_errno = ENOMEM;
    m.stop_after_ms = 120;
    struct pollfd fds[1] = { { .fd = 3, .events = POLLIN } };
    int left = 0;

    if (setjmp(m.out) == 0)
        duneos_poll_run(fds, 1, 5000, &ops);
    else
        left = 1;

    CHECK_INT(left, 1);
    CHECK(m.waited_ms <= 120 + (int)DUNEOS_STOP_SLICE_MS);
}

static void test_a_signal_during_the_failure_cadence_ends_it_with_eintr(void)
{
    mock_t m; mock_reset(&m);
    duneos_poll_ops_t ops = ops_for(&m);
    m.fail_errno = ENOMEM;
    m.signal_at = 3;   /* before, one slice, the second slice */
    struct pollfd fds[1] = { { .fd = 3, .events = POLLIN } };

    errno = 0;
    CHECK_INT(duneos_poll_run(fds, 1, 5000, &ops), -1);
    CHECK_INT(errno, EINTR);
    CHECK_INT(m.waited_ms, 2 * (int)DUNEOS_STOP_SLICE_MS);
}

static void test_a_null_stop_point_is_allowed(void)
{
    mock_t m; mock_reset(&m);
    duneos_poll_ops_t ops = { .select = mock_select, .ctx = &m };
    FD_SET(3, &m.ready_r);
    struct pollfd fds[1] = { { .fd = 3, .events = POLLIN } };

    CHECK_INT(duneos_poll_run(fds, 1, 0, &ops), 1);
}

static void test_esp_errors_become_errno(void)
{
    CHECK_INT(duneos_esp_err_to_errno(ESP_OK), 0);
    CHECK_INT(duneos_esp_err_to_errno(ESP_ERR_NOT_FOUND), -ENODEV);
    CHECK_INT(duneos_esp_err_to_errno(ESP_ERR_NO_MEM), -ENOMEM);
    CHECK_INT(duneos_esp_err_to_errno(ESP_ERR_TIMEOUT), -ETIMEDOUT);
    CHECK_INT(duneos_esp_err_to_errno(ESP_ERR_INVALID_ARG), -EINVAL);
    CHECK_INT(duneos_esp_err_to_errno(ESP_FAIL), -EIO);
    CHECK_INT(duneos_esp_err_to_errno(0x4242), -EIO);
}

static void test_a_failure_is_always_negative(void)
{
    int codes[] = { ESP_FAIL, ESP_ERR_NO_MEM, ESP_ERR_NOT_FOUND, ESP_ERR_TIMEOUT,
                    ESP_ERR_INVALID_ARG, 0x103, 0x107, -5 };
    for (unsigned i = 0; i < sizeof(codes) / sizeof(codes[0]); i++)
        CHECK(duneos_esp_err_to_errno(codes[i]) < 0);
}

int main(void)
{
    test_build_sets();
    test_ready_revents_and_count();
    test_events_not_asked_for_are_not_reported();
    test_error_revents();
    test_timeout_with_no_fds();
    test_timeout_expires_on_idle_dev_fd();
    test_bad_fd_is_pollnval();
    test_negative_fd_is_ignored();
    test_fd_beyond_the_set_is_pollnval();
    test_select_failure_waits_out_the_timeout();
    test_select_failure_waits_out_the_timeout_in_slices();
    test_select_failure_without_timeout_still_yields();
    test_select_failure_with_zero_timeout_does_not_wait();
    test_stop_point_brackets_the_wait();
    test_stop_pending_leaves_before_waiting();
    test_a_signal_before_the_wait_is_eintr_with_no_select();
    test_a_signal_after_the_wait_is_eintr_when_nothing_is_ready();
    test_a_signal_after_the_wait_keeps_the_ready_descriptors();
    test_stop_while_blocked_leaves_at_the_safe_point_after_the_wait();
    test_stop_after_a_failed_select_leaves_too();
    test_eintr_with_a_stop_pending_reaches_the_stop_point_without_waiting();
    test_eintr_without_a_stop_returns_at_once();
    test_a_stop_during_the_failure_cadence_is_reached_within_one_slice();
    test_a_signal_during_the_failure_cadence_ends_it_with_eintr();
    test_a_null_stop_point_is_allowed();
    test_esp_errors_become_errno();
    test_a_failure_is_always_negative();
    return t_report("test_poll_shim");
}
