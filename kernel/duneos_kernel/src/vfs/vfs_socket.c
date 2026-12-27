#include "duneos/vfs_socket.h"
#include "duneos/netmem.h"

#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/time.h>

#include "lwip/api.h"
#include "lwip/dns.h"
#include "lwip/memp.h"
#include "lwip/tcpip.h"
#include "lwip/priv/sockets_priv.h"

#include "duneos/netdev.h"
#include "duneos/osal.h"
#include "duneos/supervisor.h"
#include "duneos/supervisor_policy.h"
#include "duneos/vfs_posix.h"
#include "duneos/vfs_wait.h"

#include "duneos/lwip_window.h"
#include "duneos/section.h"

/* Every lwIP call of this file runs in a kernel section (section.h): its request lives
 * on the caller's stack until the TCP/IP thread has answered. A name in parentheses is a
 * call inside a section that is open already, the one of a turn (recv_in_turn). */
#define lwip_close(...) DUNEOS_SECTION(lwip_close(__VA_ARGS__))
#define lwip_fcntl(...) DUNEOS_SECTION(lwip_fcntl(__VA_ARGS__))
#define lwip_getsockopt(...) DUNEOS_SECTION(lwip_getsockopt(__VA_ARGS__))
#define lwip_sendto(...) DUNEOS_SECTION(lwip_sendto(__VA_ARGS__))
#define lwip_send(...) DUNEOS_SECTION(lwip_send(__VA_ARGS__))
#define lwip_sendmsg(...) DUNEOS_SECTION(lwip_sendmsg(__VA_ARGS__))
#define lwip_write(...) DUNEOS_SECTION(lwip_write(__VA_ARGS__))
#define lwip_ioctl(...) DUNEOS_SECTION(lwip_ioctl(__VA_ARGS__))
#define lwip_socket(...) DUNEOS_SECTION(lwip_socket(__VA_ARGS__))
#define lwip_accept(...) DUNEOS_SECTION(lwip_accept(__VA_ARGS__))
#define lwip_bind(...) DUNEOS_SECTION(lwip_bind(__VA_ARGS__))
#define lwip_listen(...) DUNEOS_SECTION(lwip_listen(__VA_ARGS__))
#define lwip_connect(...) DUNEOS_SECTION(lwip_connect(__VA_ARGS__))
#define lwip_getsockname(...) DUNEOS_SECTION(lwip_getsockname(__VA_ARGS__))
#define lwip_getpeername(...) DUNEOS_SECTION(lwip_getpeername(__VA_ARGS__))
#define lwip_setsockopt(...) DUNEOS_SECTION(lwip_setsockopt(__VA_ARGS__))
#define lwip_shutdown(...) DUNEOS_SECTION(lwip_shutdown(__VA_ARGS__))


/*
 * Readiness without a polling loop. lwIP signals a socket's state changes to the
 * netconn's callback (the one function every socket shares, lwIP's own
 * event_callback, which feeds lwIP's select). A socket made here has its netconn
 * pointed at sock_event instead: it runs lwIP's callback first, so lwIP's
 * counters are current, then raises the same readiness on the native wait queues.
 * A task blocked in select() or poll() on a device and a socket sleeps on one
 * waiter and is woken by whichever comes first. The accepted connection of a
 * listening socket inherits the callback; it is hooked again on accept anyway.
 *
 * The bits a notify records are hints to look again: the wait asks `poll`.
 */
static netconn_callback s_lwip_cb;

static bool is_handle(int handle, void *ctx)
{
    return handle == *(const int *)ctx;
}

static void sock_event(struct netconn *conn, enum netconn_evt evt, u16_t len)
{
    s_lwip_cb(conn, evt, len);

    uint32_t kinds;
    switch (evt) {
    case NETCONN_EVT_RCVPLUS:  kinds = DUNEOS_VFS_WAIT_READ; break;
    case NETCONN_EVT_SENDPLUS: kinds = DUNEOS_VFS_WAIT_WRITE; break;
    case NETCONN_EVT_ERROR:
        kinds = DUNEOS_VFS_WAIT_READ | DUNEOS_VFS_WAIT_WRITE | DUNEOS_VFS_WAIT_EXCEPT;
        break;
    default: return;
    }

    /* Negative until lwIP has numbered an accepted connection: it has no fd yet,
     * and the accept's own wake-up is the listener's. */
    int s = conn->callback_arg.socket;
    if (s < 0) return;
    duneos_vfs_notify(duneos_vfs_get(), &duneos_vfs_socket_backend, is_handle, &s, kinds);
}

static struct netconn *conn_of(int h)
{
    const struct lwip_sock *sk = lwip_socket_dbg_get_socket(h);
    return sk ? sk->conn : NULL;
}

static void hook(int h)
{
    struct netconn *c = conn_of(h);
    if (c) duneos_window_new(c);
    if (!c || !c->callback || c->callback == sock_event) return;
    if (!s_lwip_cb) s_lwip_cb = c->callback;
    c->callback = sock_event;
}

/* A failed lwIP call set errno. A result below zero must stay below zero. */
static int fail(void)
{
    int e = errno;
    return e > 0 ? -e : -EIO;
}

static void connecting_set(int h, bool on);
static void connecting_used(int h);
static void connect_refused_errno(int h);
static int sk_poll(void *ctx, int h, uint32_t kinds);

static int sk_close(void *ctx, int h)
{
    (void)ctx;
    connecting_set(h, false);
    int rc = lwip_close(h);
    netmem_socket_event(-1);
    return rc < 0 ? fail() : 0;
}

/*
 * One reader of a socket at a time: lwIP keeps what a read left over beside the socket, and two
 * tasks in it at once free it under each other. The turn is taken and given back inside the kernel
 * section of the call, so no stop ends a task that holds it, and it is never held across a wait.
 * A task that finds it taken is told "would block"; the end of the turn wakes it.
 */
_Static_assert(MEMP_NUM_NETCONN <= 32, "a bit per socket");
static uint32_t s_reading, s_turn_wanted;

static uint32_t turn_bit(int h)
{
    return 1u << ((unsigned)h % 32u);
}

static bool turn_take(int h)
{
    const uint32_t bit = turn_bit(h);
    if (!(__atomic_fetch_or(&s_reading, bit, __ATOMIC_SEQ_CST) & bit)) return true;
    __atomic_fetch_or(&s_turn_wanted, bit, __ATOMIC_SEQ_CST);
    /* Given back before it saw the request: it is ours. */
    return !(__atomic_fetch_or(&s_reading, bit, __ATOMIC_SEQ_CST) & bit);
}

static void turn_give(int h)
{
    const uint32_t bit = turn_bit(h);
    __atomic_fetch_and(&s_reading, ~bit, __ATOMIC_SEQ_CST);
    if (__atomic_fetch_and(&s_turn_wanted, ~bit, __ATOMIC_SEQ_CST) & bit)
        duneos_vfs_notify(duneos_vfs_get(), &duneos_vfs_socket_backend, is_handle, &h, DUNEOS_VFS_WAIT_READ);
}

/*
 * A blocking call never waits inside lwIP (ADR 062 S3 decision 6, ADR 060, ADR 064).
 * lwIP's own wait is a semaphore no stop request can wake, and a task deleted
 * there would leave a netconn mutex or a message for the TCP/IP thread behind.
 * So a socket in blocking mode is run as non-blocking attempts: lwIP is asked
 * without waiting (MSG_DONTWAIT; a poll before accept; a non-blocking connect),
 * and when it would block the task waits on the native wait queues, one
 * DUNEOS_STOP_SLICE_MS at a time. Between two attempts the task holds nothing of
 * lwIP's, and that is where the safe point is: a stop ends the app there, a
 * signal handler that returns ends the call with EINTR. SO_RCVTIMEO and
 * SO_SNDTIMEO are kept here, since lwIP's timeout lives in the wait it no longer
 * does. A socket the app made non-blocking, or a MSG_DONTWAIT call, goes to lwIP
 * as it always did.
 */
typedef struct {
    int      fd;
    int      h;
    int      timeout_opt;   /* SO_RCVTIMEO, SO_SNDTIMEO, or 0 for none */
    bool     armed;
    uint32_t start;
    uint32_t limit_ms;   /* 0: none */
} wait_t;

static bool would_block(void)
{
    return errno == EAGAIN;   /* lwIP's EWOULDBLOCK is the same value */
}

static bool is_nonblocking(int h)
{
    const struct netconn *c = conn_of(h);
    return c && netconn_is_nonblocking(c);
}

static uint32_t timeout_ms_of(int h, int opt)
{
    if (opt == 0) return 0;
    struct timeval tv;
    memset(&tv, 0, sizeof(tv));
    socklen_t len = sizeof(tv);
    if (lwip_getsockopt(h, SOL_SOCKET, opt, &tv, &len) < 0) return 0;
    if (tv.tv_sec < 0 || tv.tv_usec < 0) return 0;
    uint64_t ms = (uint64_t)tv.tv_sec * 1000u + (uint64_t)tv.tv_usec / 1000u;
    if (ms == 0 && tv.tv_usec > 0) ms = 1;
    return ms > UINT32_MAX ? UINT32_MAX : (uint32_t)ms;
}

static uint32_t left_ms(wait_t *w)
{
    if (!w->armed) {
        w->armed    = true;
        w->start    = osal_uptime_ms();
        w->limit_ms = timeout_ms_of(w->h, w->timeout_opt);
    }
    if (w->limit_ms == 0) return UINT32_MAX;
    uint32_t used = osal_uptime_ms() - w->start;
    /* Both ends are truncated: the counted milliseconds may be nearly one short. */
    return used > w->limit_ms ? 0 : used < w->limit_ms ? w->limit_ms - used : 1u;
}

/* One slice of waiting for the fd to become readable or writable. 0: look
 * again. -EINTR: a signal was delivered at this safe point. -EAGAIN: the
 * socket's timeout is spent. A stop that ends the app does not return. */
static int block_step(wait_t *w, bool writing)
{
    if (duneos_supervisor_signal_point()) return -EINTR;
    uint32_t left = left_ms(w);
    if (left == 0) return -EAGAIN;
    uint32_t slice = left < DUNEOS_STOP_SLICE_MS ? left : DUNEOS_STOP_SLICE_MS;

    fd_set set;
    FD_ZERO(&set);
    FD_SET(w->fd, &set);
    struct timeval tv = { .tv_sec = 0, .tv_usec = (suseconds_t)slice * 1000 };
    int rc = duneos_vfs_select(duneos_vfs_get(), w->fd + 1, writing ? NULL : &set,
                               writing ? &set : NULL, NULL, &tv);
    if (rc == -EBADF) return -EBADF;
    if (rc == -ENOMEM) osal_delay_ms(slice);
    return 0;
}

typedef enum { OP_RECV, OP_SEND, OP_RECVMSG, OP_SENDMSG } xfer_op_t;

typedef struct {
    xfer_op_t              op;
    int                    h;
    void                  *buf;
    size_t                 len;
    struct sockaddr       *from;
    socklen_t             *fromlen;
    const struct sockaddr *to;
    socklen_t              tolen;
    struct msghdr         *msg;
} xfer_t;

static ssize_t recv_in_turn(const xfer_t *x, size_t done, int flags)
{
    if (!turn_take(x->h)) {
        errno = EAGAIN;
        return -1;
    }
    uint8_t *p = (uint8_t *)x->buf + done;
    const ssize_t n = x->op == OP_RECVMSG ? (lwip_recvmsg)(x->h, x->msg, flags)
                    : x->from ? (lwip_recvfrom)(x->h, p, x->len - done, flags, x->from, x->fromlen)
                              : (lwip_recv)(x->h, p, x->len - done, flags);
    const int e = errno;
    turn_give(x->h);
    errno = e;
    return n;
}
#define recv_in_turn(...) DUNEOS_SECTION(recv_in_turn(__VA_ARGS__))

static ssize_t xfer_once(const xfer_t *x, size_t done, int flags)
{
    uint8_t *p = (uint8_t *)x->buf + done;
    switch (x->op) {
    case OP_RECV:
    case OP_RECVMSG: return recv_in_turn(x, done, flags);
    case OP_SEND:
        return x->to ? lwip_sendto(x->h, p, x->len - done, flags, x->to, x->tolen)
                     : lwip_send(x->h, p, x->len - done, flags);
    case OP_SENDMSG: return lwip_sendmsg(x->h, x->msg, flags);
    }
    errno = EINVAL;
    return -1;
}

static bool stream_socket(int h)
{
    int type = 0;
    socklen_t len = sizeof(type);
    return lwip_getsockopt(h, SOL_SOCKET, SO_TYPE, &type, &len) == 0 && type == SOCK_STREAM;
}

/* A transfer. `all` keeps going until `len` bytes moved (a blocking send; a
 * receive with MSG_WAITALL on a stream), as lwIP's own wait did. Returns the
 * count, or -1 with errno; a count already moved wins over a later failure. */
static ssize_t xfer_run(int fd, const xfer_t *x, int flags, bool writing, bool all)
{
    if ((flags & MSG_DONTWAIT) || is_nonblocking(x->h)) return xfer_once(x, 0, flags);

    wait_t w = { .fd = fd, .h = x->h,
                 .timeout_opt = writing ? SO_SNDTIMEO : SO_RCVTIMEO };
    int tryflags = (flags & ~MSG_WAITALL) | MSG_DONTWAIT;
    size_t done = 0;
    for (;;) {
        ssize_t n = xfer_once(x, done, tryflags);
        if (n >= 0) {
            if (!all) return n;
            done += (size_t)n;
            if (done >= x->len || n == 0) return (ssize_t)done;
            continue;
        }
        if (!would_block()) return done ? (ssize_t)done : -1;
        int rc = block_step(&w, writing);
        if (rc < 0) {
            if (done) return (ssize_t)done;
            errno = -rc;
            return -1;
        }
    }
}

/* Data moved: the connection is established, so a later reset is a reset. */
static ssize_t xfer(int fd, const xfer_t *x, int flags, bool writing, bool all)
{
    ssize_t n = xfer_run(fd, x, flags, writing, all);
    if (n > 0) connecting_used(x->h);
    if (n < 0) connect_refused_errno(x->h);
    return n;
}

/* The backend hands a call its lwIP handle, not the fd the wait queues key on:
 * any fd of the table that names the handle will do, a dup'd one is notified
 * with its twin. */
static int fd_of_handle(int h)
{
    duneos_vfs_t *v = duneos_vfs_get();
    for (int fd = 0; fd < DUNEOS_VFS_FD_MAX; fd++) {
        duneos_vfs_target_t t;
        if (duneos_vfs_fd_get(&v->fds, fd, &t) == 0 &&
            t.backend == &duneos_vfs_socket_backend && t.handle == h)
            return fd;
    }
    return -1;
}

static ssize_t sk_read(void *ctx, int h, void *buf, size_t n)
{
    (void)ctx;
    xfer_t x = { .op = OP_RECV, .h = h, .buf = buf, .len = n };
    int fd = fd_of_handle(h);
    if (fd < 0) return -EBADF;      /* closed since the caller looked it up */
    ssize_t rc = xfer(fd, &x, 0, false, false);
    return rc < 0 ? fail() : rc;
}

static ssize_t sk_write(void *ctx, int h, const void *buf, size_t n)
{
    (void)ctx;
    xfer_t x = { .op = OP_SEND, .h = h, .buf = (void *)buf, .len = n };
    int fd = fd_of_handle(h);
    ssize_t rc = fd < 0 ? lwip_write(h, buf, n) : xfer(fd, &x, 0, true, true);
    return rc < 0 ? fail() : rc;
}

static int sk_fstat(void *ctx, int h, struct stat *st)
{
    (void)ctx; (void)h;
    memset(st, 0, sizeof(*st));
    st->st_mode = S_IFSOCK;
    return 0;
}

static int sk_fcntl(void *ctx, int h, int cmd, int arg)
{
    (void)ctx;
    int rc = lwip_fcntl(h, cmd, arg);
    return rc < 0 ? fail() : rc;
}

/* FIONREAD looks at what the last read left over: it takes its turn. */
static int pending_bytes(int h, void *arg)
{
    if (!arg) return -EINVAL;
    int n = 0;
    duneos_supervisor_io_enter();
    while (!turn_take(h)) osal_delay_ms(1);
    int rc = (lwip_ioctl)(h, FIONREAD, &n);
    if (rc < 0) rc = fail();
    turn_give(h);
    if (rc >= 0) *(int *)arg = n;
    duneos_supervisor_io_leave();
    return rc;
}

static int sk_ioctl(void *ctx, int h, int cmd, void *arg)
{
    (void)ctx;
    if (netdev_ioctl_claims(cmd)) {
        /* The interface requests are the app's struct ifreq or rtentry, whichever
         * is larger being the bound: a pointer that does not hold either is refused. */
        const size_t need = cmd == DUNEOS_SIOCADDRT || cmd == DUNEOS_SIOCDELRT
                                ? sizeof(struct duneos_rtentry) : sizeof(struct duneos_ifreq);
        if (!arg || !duneos_supervisor_check_app_writable_ptr(arg, need)) return -EFAULT;
        return netdev_ioctl(cmd, arg);
    }
    if (cmd == (int)FIONREAD) return pending_bytes(h, arg);
    int rc = lwip_ioctl(h, cmd, arg);
    return rc < 0 ? fail() : rc;
}

static int poll_now(int h, uint32_t kinds)
{
    struct pollfd p = { .fd = h, .events = 0, .revents = 0 };
    if (kinds & DUNEOS_VFS_WAIT_READ)  p.events |= POLLIN;
    if (kinds & DUNEOS_VFS_WAIT_WRITE) p.events |= POLLOUT;

    int rc = (lwip_poll)(&p, 1, 0);
    if (p.revents & POLLNVAL) return -EBADF;
    if (rc < 0) return fail();

    uint32_t ready = 0;
    if (p.revents & (POLLIN | POLLHUP)) ready |= DUNEOS_VFS_WAIT_READ;
    if (p.revents & POLLOUT)            ready |= DUNEOS_VFS_WAIT_WRITE;
    if (p.revents & POLLERR)            ready |= DUNEOS_VFS_WAIT_EXCEPT;
    return (int)ready;
}

/* lwip_poll with a zero timeout only scans the socket's counters: it never
 * blocks and never takes a select entry. In the middle of a read they do not count
 * what it will leave over: a socket being read is looked at again after the read. */
static int poll_in_turn(int h, uint32_t kinds)
{
    if ((kinds & DUNEOS_VFS_WAIT_READ) && !turn_take(h)) {
        kinds &= ~(uint32_t)DUNEOS_VFS_WAIT_READ;
        return kinds ? poll_now(h, kinds) : 0;
    }
    const int rc = poll_now(h, kinds);
    if (kinds & DUNEOS_VFS_WAIT_READ) turn_give(h);
    return rc;
}

static int sk_poll(void *ctx, int h, uint32_t kinds)
{
    (void)ctx;
    return DUNEOS_SECTION(poll_in_turn(h, kinds));
}

const duneos_vfs_backend_t duneos_vfs_socket_backend = {
    .name  = "lwip socket",
    .waits = true,
    .close = sk_close,
    .read  = sk_read,
    .write = sk_write,
    .fstat = sk_fstat,
    .fcntl = sk_fcntl,
    .ioctl = sk_ioctl,
    .poll  = sk_poll,
};

static int adopt(int h)
{
    hook(h);
    /* Counted first: a refused adopt closes the socket through sk_close, which counts it out. */
    netmem_socket_event(1);
    int fd = duneos_vfs_adopt(duneos_vfs_get(), &duneos_vfs_socket_backend, NULL, h);
    if (fd < 0) {
        errno = -fd;
        return -1;
    }
    return fd;
}

/* lwIP waits on the calling task's own semaphore, made at its first call, and does not ask whether
 * there was memory for it: the wait would end at once, with the request still in use. */
static bool task_can_wait(void)
{
    if (osal_task_sem()) return true;
    errno = ENOMEM;
    return false;
}

static int handle_of(int fd)
{
    if (!task_can_wait()) return -1;
    int h = duneos_vfs_handle_of(duneos_vfs_get(), fd, &duneos_vfs_socket_backend);
    if (h < 0) errno = -h;
    return h;
}

/* The calls POSIX-06 added tell a closed fd (EBADF) from one that is open and
 * not a socket (ENOTSOCK). */
static int handle_of_strict(int fd)
{
    if (!task_can_wait()) return -1;
    duneos_vfs_target_t t;
    int rc = duneos_vfs_fd_get(&duneos_vfs_get()->fds, fd, &t);
    if (rc < 0) {
        errno = -rc;
        return -1;
    }
    if (t.backend != &duneos_vfs_socket_backend) {
        errno = ENOTSOCK;
        return -1;
    }
    return t.handle;
}

int duneos_sock_socket(int domain, int type, int protocol)
{
    if (!duneos_net_stack_up()) {
        errno = ENETDOWN;
        return -1;
    }
    if (!task_can_wait()) return -1;
    int h = lwip_socket(domain, type, protocol);
    return h < 0 ? -1 : adopt(h);
}

/* 1 when the listener has a connection queued (or an error to report), which
 * lwip_accept then returns without waiting. */
static bool accept_ready(int h)
{
    return sk_poll(NULL, h, DUNEOS_VFS_WAIT_READ) != 0;
}

/* One accepter at a time takes a connection, and it checks that one is queued under that
 * claim: two threads on one listener that both saw it ready would otherwise let the second
 * call lwip_accept on an empty queue and wait for the next connection inside the section.
 * The claim lasts for a non-blocking accept, the adoption and the caller's record, never
 * for a wait: a thread that finds it taken waits a millisecond at a time. */
static bool s_accepting;

/* The accept that takes the connection, the fd it becomes and what the caller records
 * about it are one section: a stop between them would leave a connection nobody owns.
 * The wait for a connection is outside it (ADR 060): a section held across a wait the app
 * itself may never end (a peer that never connects, a SIGTERM it ignores) cannot be
 * stopped, nor caught by its watchdog. *blocked: lwIP had nothing yet. */
static int accept_adopt(int h, struct sockaddr *addr, socklen_t *addrlen,
                        void (*adopted)(int fd), bool *blocked)
{
    *blocked = false;
    duneos_supervisor_io_enter();
    while (__atomic_test_and_set(&s_accepting, __ATOMIC_ACQUIRE)) osal_delay_ms(1);
    int fd = -1;
    int e = EAGAIN;
    struct sockaddr_storage peer;
    socklen_t plen = sizeof(peer);
    if (!accept_ready(h)) {
        *blocked = true;
    } else {
        int nh = lwip_accept(h, addr ? (struct sockaddr *)&peer : NULL, addr ? &plen : NULL);
        e = errno;
        if (nh >= 0) {
            fd = adopt(nh);
            e = errno;
            if (fd >= 0 && adopted) adopted(fd);
        }
    }
    __atomic_clear(&s_accepting, __ATOMIC_RELEASE);
    /* The app's own pointers are written only now: a fault on them must not strand the
     * claim, which would stop every accept of the kernel. A short buffer is truncated and
     * the real length reported, as POSIX says. */
    if (fd >= 0 && addr && addrlen) {
        socklen_t room = *addrlen;
        memcpy(addr, &peer, room < plen ? room : plen);
        *addrlen = plen;
    }
    duneos_supervisor_io_leave();
    errno = e;
    return fd;
}

int duneos_sock_accept_adopt(int s, struct sockaddr *addr, socklen_t *addrlen,
                             void (*adopted)(int fd))
{
    int h = handle_of(s);
    if (h < 0) return -1;
    bool blocked;
    if (is_nonblocking(h)) return accept_adopt(h, addr, addrlen, adopted, &blocked);

    wait_t w = { .fd = s, .h = h, .timeout_opt = SO_RCVTIMEO };
    for (;;) {
        int fd = accept_adopt(h, addr, addrlen, adopted, &blocked);
        if (fd >= 0 || !blocked) return fd;
        int rc = block_step(&w, false);
        if (rc < 0) {
            errno = -rc;
            return -1;
        }
    }
}

int duneos_sock_accept(int s, struct sockaddr *addr, socklen_t *addrlen)
{
    return duneos_sock_accept_adopt(s, addr, addrlen, NULL);
}

int duneos_sock_bind(int s, const struct sockaddr *name, socklen_t namelen)
{
    int h = handle_of(s);
    return h < 0 ? -1 : lwip_bind(h, name, namelen);
}

int duneos_sock_listen(int s, int backlog)
{
    int h = handle_of(s);
    return h < 0 ? -1 : lwip_listen(h, backlog);
}

/*
 * lwIP answers a connect that the peer's RST ended with ERR_RST, which it maps to
 * ECONNRESET; on Linux that is ECONNREFUSED, and ECONNRESET is for a connection
 * that had been established. The handles whose connect is in progress are kept
 * here until SO_ERROR reports how it ended, so the reset can be told apart.
 * A handle leaves the table when SO_ERROR settles it, when data first moves on it
 * (an app that never asks SO_ERROR) and at close. Beyond the table a reset keeps
 * lwIP's ECONNRESET.
 */
#define CONNECTING_MAX 16

static int s_connecting[CONNECTING_MAX];
static int s_connecting_count;
static osal_spinlock_t s_connecting_lock = OSAL_SPINLOCK_INIT;

static void connecting_set(int h, bool on)
{
    osal_critical_enter(&s_connecting_lock);
    int free_slot = -1;
    for (int i = 0; i < CONNECTING_MAX; i++) {
        if (s_connecting[i] == h) {
            if (!on) {
                s_connecting[i] = 0;
                s_connecting_count--;
            }
            free_slot = -2;
            break;
        }
        if (s_connecting[i] == 0 && free_slot == -1) free_slot = i;
    }
    if (on && free_slot >= 0) {
        s_connecting[free_slot] = h;
        s_connecting_count++;
    }
    osal_critical_exit(&s_connecting_lock);
}

/* The unlocked count only spares the data path a scan: a stale read costs one. */
static void connecting_used(int h)
{
    if (s_connecting_count > 0) connecting_set(h, false);
}

static bool connecting_is(int h)
{
    bool in = false;
    osal_critical_enter(&s_connecting_lock);
    for (int i = 0; i < CONNECTING_MAX; i++) in = in || s_connecting[i] == h;
    osal_critical_exit(&s_connecting_lock);
    return in;
}

/* The SO_ERROR value of a socket whose connect was in progress. */
static int connect_error(int h, int soerr)
{
    if (!connecting_is(h)) return soerr;
    if (soerr == ECONNRESET) {
        connecting_set(h, false);
        return ECONNREFUSED;
    }
    if (soerr != 0) {
        connecting_set(h, false);
        return soerr;
    }
    /* lwIP's getpeername answers during SYN_SENT; only a writable socket with no
     * error has finished the handshake. */
    int ready = sk_poll(NULL, h, DUNEOS_VFS_WAIT_WRITE);
    if (ready > 0 && (ready & DUNEOS_VFS_WAIT_WRITE) && !(ready & DUNEOS_VFS_WAIT_EXCEPT))
        connecting_set(h, false);
    return 0;
}

/* A call that lwIP fails with the reset of a connect still held: Linux says refused. */
static void connect_refused_errno(int h)
{
    if (errno == ECONNRESET && connecting_is(h)) {
        connecting_set(h, false);
        errno = ECONNREFUSED;
    }
}

/* lwIP's blocking connect waits on a semaphore. A socket in blocking mode is put
 * in non-blocking mode for the call that starts the connection, handed back, and
 * the completion is waited for here: writable means connected, SO_ERROR says how
 * it went. */
int duneos_sock_connect(int s, const struct sockaddr *name, socklen_t namelen)
{
    int h = handle_of(s);
    if (h < 0) return -1;
    if (is_nonblocking(h)) {
        int nrc = lwip_connect(h, name, namelen);
        if (nrc < 0 && errno == EINPROGRESS) {
            int keep = errno;
            connecting_set(h, true);
            errno = keep;
        } else if (nrc < 0) {
            connect_refused_errno(h);
        }
        return nrc;
    }

    lwip_fcntl(h, F_SETFL, O_NONBLOCK);
    int rc = lwip_connect(h, name, namelen);
    int err = errno;
    lwip_fcntl(h, F_SETFL, 0);
    if (rc == 0) return 0;
    if (err != EINPROGRESS) {
        errno = err;
        return -1;
    }
    connecting_set(h, true);

    wait_t w = { .fd = s, .h = h };
    for (;;) {
        int ready = sk_poll(NULL, h, DUNEOS_VFS_WAIT_WRITE);
        if (ready < 0) {
            connecting_set(h, false);
            errno = -ready;
            return -1;
        }
        if (ready != 0) break;
        int brc = block_step(&w, true);
        /* An interrupted or timed-out connect keeps running in lwIP: the entry stays
         * until SO_ERROR settles it or the socket is closed. */
        if (brc < 0) {
            errno = -brc;
            return -1;
        }
    }
    int soerr = 0;
    socklen_t len = sizeof(soerr);
    if (lwip_getsockopt(h, SOL_SOCKET, SO_ERROR, &soerr, &len) < 0) {
        connecting_set(h, false);
        return -1;
    }
    soerr = connect_error(h, soerr);
    connecting_set(h, false);
    if (soerr != 0) {
        errno = soerr;
        return -1;
    }
    return 0;
}

static bool user_buffer_ok(const void *p, size_t len, bool writable)
{
    if (len == 0) return true;
    return writable ? duneos_supervisor_check_app_writable_ptr(p, len)
                    : duneos_supervisor_check_user_ptr(p, len);
}

ssize_t duneos_sock_send(int s, const void *data, size_t size, int flags)
{
    int h = handle_of(s);
    if (h < 0) return -1;
    if (!user_buffer_ok(data, size, false)) {
        errno = EFAULT;
        return -1;
    }
    xfer_t x = { .op = OP_SEND, .h = h, .buf = (void *)data, .len = size };
    return xfer(s, &x, flags, true, true);
}

ssize_t duneos_sock_recv(int s, void *mem, size_t len, int flags)
{
    int h = handle_of(s);
    if (h < 0) return -1;
    if (!user_buffer_ok(mem, len, true)) {
        errno = EFAULT;
        return -1;
    }
    xfer_t x = { .op = OP_RECV, .h = h, .buf = mem, .len = len };
    return xfer(s, &x, flags, false, (flags & MSG_WAITALL) && stream_socket(h));
}

ssize_t duneos_sock_sendto(int s, const void *data, size_t size, int flags,
                           const struct sockaddr *to, socklen_t tolen)
{
    int h = handle_of(s);
    if (h < 0) return -1;
    if (!user_buffer_ok(data, size, false)) {
        errno = EFAULT;
        return -1;
    }
    xfer_t x = { .op = OP_SEND, .h = h, .buf = (void *)data, .len = size,
                 .to = to, .tolen = tolen };
    return xfer(s, &x, flags, true, true);
}

ssize_t duneos_sock_recvfrom(int s, void *mem, size_t len, int flags,
                             struct sockaddr *from, socklen_t *fromlen)
{
    int h = handle_of(s);
    if (h < 0) return -1;
    if (!user_buffer_ok(mem, len, true) ||
        (from && (!user_buffer_ok(fromlen, sizeof(*fromlen), true) || !user_buffer_ok(from, *fromlen, true)))) {
        errno = EFAULT;
        return -1;
    }
    xfer_t x = { .op = OP_RECV, .h = h, .buf = mem, .len = len,
                 .from = from, .fromlen = fromlen };
    return xfer(s, &x, flags, false, (flags & MSG_WAITALL) && stream_socket(h));
}

/* The message header and every buffer it names belong to the app, as read() and
 * write() require of theirs. */
static bool msg_ok(const struct msghdr *msg, bool receiving)
{
    if (!user_buffer_ok(msg, sizeof(*msg), receiving)) return false;
    const int n = (int)msg->msg_iovlen;
    if (n < 0) return false;
    if (msg->msg_name && !user_buffer_ok(msg->msg_name, msg->msg_namelen, receiving)) return false;
    if (!user_buffer_ok(msg->msg_iov, (size_t)n * sizeof(struct iovec), false)) return false;
    for (int i = 0; i < n; i++)
        if (!user_buffer_ok(msg->msg_iov[i].iov_base, msg->msg_iov[i].iov_len, receiving))
            return false;
    return true;
}

ssize_t duneos_sock_sendmsg(int s, const struct msghdr *msg, int flags)
{
    int h = handle_of_strict(s);
    if (h < 0) return -1;
    if (!msg || !msg_ok(msg, false)) {
        errno = EFAULT;
        return -1;
    }
    xfer_t x = { .op = OP_SENDMSG, .h = h, .msg = (struct msghdr *)msg };
    return xfer(s, &x, flags, true, false);
}

ssize_t duneos_sock_recvmsg(int s, struct msghdr *msg, int flags)
{
    int h = handle_of_strict(s);
    if (h < 0) return -1;
    if (!msg || !msg_ok(msg, true)) {
        errno = EFAULT;
        return -1;
    }
    xfer_t x = { .op = OP_RECVMSG, .h = h, .msg = msg };
    return xfer(s, &x, flags, false, false);
}

int duneos_sock_getsockname(int s, struct sockaddr *addr, socklen_t *addrlen)
{
    int h = handle_of_strict(s);
    return h < 0 ? -1 : lwip_getsockname(h, addr, addrlen);
}

int duneos_sock_getpeername(int s, struct sockaddr *addr, socklen_t *addrlen)
{
    int h = handle_of_strict(s);
    return h < 0 ? -1 : lwip_getpeername(h, addr, addrlen);
}

int duneos_sock_setsockopt(int s, int level, int optname, const void *optval,
                           socklen_t optlen)
{
    int h = handle_of(s);
    return h < 0 ? -1 : lwip_setsockopt(h, level, optname, optval, optlen);
}

int duneos_sock_getsockopt(int s, int level, int optname, void *optval,
                           socklen_t *optlen)
{
    int h = handle_of(s);
    if (h < 0) return -1;
    int rc = lwip_getsockopt(h, level, optname, optval, optlen);
    if (rc == 0 && level == SOL_SOCKET && optname == SO_ERROR && optval &&
        optlen && *optlen >= sizeof(int)) {
        int soerr;
        memcpy(&soerr, optval, sizeof(soerr));
        soerr = connect_error(h, soerr);
        memcpy(optval, &soerr, sizeof(soerr));
    }
    return rc;
}

int duneos_sock_shutdown(int s, int how)
{
    int h = handle_of(s);
    return h < 0 ? -1 : lwip_shutdown(h, how);
}

/*
 * getaddrinfo results are lwIP's, taken from the kernel heap (MEMP_MEM_MALLOC),
 * so a killed app would leak them. A list handed to an app is remembered with
 * its task until freeaddrinfo; duneos_sock_task_reap releases what is left when
 * the supervisor deletes the task. The table is fixed (nothing is allocated per
 * lookup): when it is full the lookup fails with EAI_MEMORY, so no list ever
 * leaves untracked.
 */
#define AINFO_MAX 16

static struct {
    const void      *owner;
    struct addrinfo *list;
} s_ainfo[AINFO_MAX];
static osal_spinlock_t s_ainfo_lock = OSAL_SPINLOCK_INIT;

static bool ainfo_track(const void *owner, struct addrinfo *list)
{
    bool ok = false;
    osal_critical_enter(&s_ainfo_lock);
    for (int i = 0; i < AINFO_MAX && !ok; i++) {
        if (s_ainfo[i].list) continue;
        s_ainfo[i].owner = owner;
        s_ainfo[i].list  = list;
        ok = true;
    }
    osal_critical_exit(&s_ainfo_lock);
    return ok;
}

static bool ainfo_untrack(const struct addrinfo *list)
{
    bool found = false;
    osal_critical_enter(&s_ainfo_lock);
    for (int i = 0; i < AINFO_MAX && !found; i++) {
        if (s_ainfo[i].list != list) continue;
        s_ainfo[i].list = NULL;
        found = true;
    }
    osal_critical_exit(&s_ainfo_lock);
    return found;
}

/*
 * A name lookup keeps its request in kernel-owned memory (STOP-FORCE-01). lwIP's own
 * getaddrinfo waits on a semaphore and a message that live on the caller's stack, and
 * the TCP/IP thread signals them when the answer, or its timeout, arrives: a caller
 * that left meanwhile, a stop being one, would have a freed stack and a freed
 * semaphore written to. Here the resolver is asked first, through its callback
 * interface, with a heap request; the caller waits on the request's own semaphore, one
 * DUNEOS_STOP_SLICE_MS at a time, inside a kernel section so it is never deleted
 * there. A caller that stops waiting abandons the request, and whichever side
 * finishes second frees it: a late answer touches nothing of the caller. The wait ends
 * with the stop, or once a delivered stop's grace is over (a handler that returned, or
 * SIG_IGN, does not end the lookup before that, as on Linux; the request is then made
 * again). The addresses of the answer are kept in the request, and the result is built
 * from them as lwIP's getaddrinfo builds its own (gai_build): every address of the
 * answer, ai_canonname and AI_V4MAPPED, in lwIP's blocks, so lwip_freeaddrinfo frees
 * them. lwIP is never asked again: an answer with a TTL of 0 is not kept in its cache,
 * and a second query would wait on a stack semaphore this file exists to avoid.
 */
#define DNS_NAME_MAX      255
#define DNS_WAIT_MAX_MS   20000u

#ifndef DNS_MAX_HOST_IP
#define DNS_MAX_HOST_IP   1
#endif

enum { DNS_PENDING, DNS_ANSWERED, DNS_ABANDONED };

typedef struct {
    osal_sem_t  done;
    int         state;
    bool        ok;
    uint8_t     type;
    ip_addr_t   addr[DNS_MAX_HOST_IP];
    char        name[];
} dns_req_t;

static void dns_req_free(dns_req_t *r)
{
    if (r->done) osal_sem_destroy(r->done);
    free(r);
}

/* The side that finds the other already gone frees the request; the answering side
 * frees it only after its give, so the semaphore it signals is never freed under it,
 * and an abandoning caller that lost the race waits for that give before freeing. */
static void dns_finish(dns_req_t *r, bool ok)
{
    r->ok = ok;
    int expect = DNS_PENDING;
    if (__atomic_compare_exchange_n(&r->state, &expect, DNS_ANSWERED, false,
                                    __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE))
        osal_sem_give(r->done);
    else
        dns_req_free(r);
}

static void dns_found(const char *name, const ip_addr_t *addr, void *arg)
{
    (void)name;
    dns_req_t *r = arg;
    if (addr) memcpy(r->addr, addr, sizeof(r->addr));
    dns_finish(r, addr != NULL);
}

static void dns_start(void *arg)
{
    dns_req_t *r = arg;
    if (__atomic_load_n(&r->state, __ATOMIC_ACQUIRE) == DNS_ABANDONED) {
        dns_req_free(r);
        return;
    }
    err_t e = dns_gethostbyname_addrtype(r->name, r->addr, dns_found, r, r->type);
    if (e == ERR_INPROGRESS) return;
    dns_finish(r, e == ERR_OK);
}

static void dns_abandon(dns_req_t *r)
{
    int expect = DNS_PENDING;
    if (__atomic_compare_exchange_n(&r->state, &expect, DNS_ABANDONED, false,
                                    __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE))
        return;
    /* The answer won: its give is under way or done. Take it before freeing, or the
     * answering side signals a semaphore that no longer exists. */
    (void)osal_sem_take(r->done, OSAL_WAIT_FOREVER);
    dns_req_free(r);
}

static uint8_t dns_type_of(const struct addrinfo *hints)
{
    int fam = hints ? hints->ai_family : AF_UNSPEC;
#if LWIP_IPV4 && LWIP_IPV6
    if (fam == AF_INET6) {
#ifdef AI_V4MAPPED
        if (hints->ai_flags & AI_V4MAPPED) return LWIP_DNS_ADDRTYPE_IPV6_IPV4;
#endif
        return LWIP_DNS_ADDRTYPE_IPV6;
    }
    if (fam == AF_INET) return LWIP_DNS_ADDRTYPE_IPV4;
    return LWIP_DNS_ADDRTYPE_IPV4_IPV6;
#else
    (void)fam;
    return LWIP_DNS_ADDRTYPE_DEFAULT;
#endif
}

/* 0 once the resolver answered, its addresses copied to `out`, or an EAI_* code. Called
 * inside a kernel section. */
static int dns_lookup(const char *node, const struct addrinfo *hints, ip_addr_t *out)
{
    const size_t len = strlen(node);
    if (len > DNS_NAME_MAX) return EAI_FAIL;
    uint32_t waited = 0;
    for (;;) {
        dns_req_t *r = calloc(1, sizeof(*r) + len + 1);
        if (!r) return EAI_MEMORY;
        r->done = osal_sem_create_binary();
        if (!r->done) {
            free(r);
            return EAI_MEMORY;
        }
        memcpy(r->name, node, len + 1);
        r->type = dns_type_of(hints);
        if (tcpip_callback(dns_start, r) != ERR_OK) {
            dns_req_free(r);
            return EAI_MEMORY;
        }

        for (;;) {
            if (osal_sem_take(r->done, DUNEOS_STOP_SLICE_MS) == 0) {
                int rc = r->ok ? 0 : EAI_FAIL;
                if (rc == 0) memcpy(out, r->addr, sizeof(r->addr));
                dns_req_free(r);
                return rc;
            }
            waited += DUNEOS_STOP_SLICE_MS;
            if (waited >= DNS_WAIT_MAX_MS) {
                dns_abandon(r);
                return EAI_AGAIN;
            }
            if (duneos_supervisor_stop_overdue()) {
                dns_abandon(r);
                return EAI_AGAIN;
            }
            if (!duneos_supervisor_stop_pending()) continue;
            dns_abandon(r);
            duneos_supervisor_io_leave();
            duneos_supervisor_io_enter();
            if (duneos_supervisor_stop_pending()) return EAI_AGAIN;
            break;
        }
    }
}

/* lwIP's own order of refusals, so that a bad argument is reported before a query goes out.
 * `*port` is the numeric service, 0 without one. */
static int gai_precheck(const char *node, const char *service, const struct addrinfo *hints,
                        int *port)
{
    *port = 0;
    if (!node && !service) return EAI_NONAME;
    if (hints) {
        int fam = hints->ai_family;
        if (fam != AF_UNSPEC
#if LWIP_IPV4
            && fam != AF_INET
#endif
#if LWIP_IPV6
            && fam != AF_INET6
#endif
           )
            return EAI_FAMILY;
    }
    if (service) {
        int p = atoi(service);
        if (p == 0 && service[0] != '0') return EAI_SERVICE;
        if (p < 0 || p > 0xffff) return EAI_SERVICE;
        *port = p;
    }
    return 0;
}

#ifndef GAI_SET_LEN
#define GAI_SET_LEN(sa, n) (((struct sockaddr *)(sa))->sa_len = (u8_t)(n))
#endif

/* One result block, as lwIP's create_addrinfo makes it: a block of lwIP's NETDB pool, which
 * lwip_freeaddrinfo gives back, holding the addrinfo, its sockaddr and, for the first
 * address, the canonical name. */
static struct addrinfo *gai_entry(ip_addr_t a, const char *node, size_t namelen, int port,
                                  const struct addrinfo *hints, bool canon)
{
#if LWIP_IPV4 && LWIP_IPV6
    if (hints && hints->ai_family == AF_INET6 && (hints->ai_flags & AI_V4MAPPED) &&
        !IP_IS_V6_VAL(a)) {
        ip4_2_ipv4_mapped_ipv6(ip_2_ip6(&a), ip_2_ip4(&a));
        IP_SET_TYPE_VAL(a, IPADDR_TYPE_V6);
    }
#endif
    const size_t total = sizeof(struct addrinfo) + sizeof(struct sockaddr_storage) + namelen + 1;
    struct addrinfo *ai = memp_malloc(MEMP_NETDB);
    if (!ai) return NULL;
    memset(ai, 0, total);
    struct sockaddr_storage *sa = (struct sockaddr_storage *)(void *)((uint8_t *)ai + sizeof(*ai));
    if (IP_IS_V6_VAL(a)) {
#if LWIP_IPV6
        struct sockaddr_in6 *sa6 = (struct sockaddr_in6 *)sa;
        inet6_addr_from_ip6addr(&sa6->sin6_addr, ip_2_ip6(&a));
        sa6->sin6_family = AF_INET6;
        GAI_SET_LEN(sa6, sizeof(*sa6));
        sa6->sin6_port = PP_HTONS((u16_t)port);
        sa6->sin6_scope_id = ip6_addr_zone(ip_2_ip6(&a));
        ai->ai_family = AF_INET6;
#endif
    } else {
#if LWIP_IPV4
        struct sockaddr_in *sa4 = (struct sockaddr_in *)sa;
        inet_addr_from_ip4addr(&sa4->sin_addr, ip_2_ip4(&a));
        sa4->sin_family = AF_INET;
        GAI_SET_LEN(sa4, sizeof(*sa4));
        sa4->sin_port = PP_HTONS((u16_t)port);
        ai->ai_family = AF_INET;
#endif
    }
    if (hints) {
        ai->ai_socktype = hints->ai_socktype;
        ai->ai_protocol = hints->ai_protocol;
    }
    if (canon && hints && (hints->ai_flags & AI_CANONNAME)) {
        ai->ai_canonname = (char *)ai + sizeof(*ai) + sizeof(struct sockaddr_storage);
        memcpy(ai->ai_canonname, node, namelen);
        ai->ai_canonname[namelen] = '\0';
    }
    ai->ai_addrlen = sizeof(struct sockaddr_storage);
    ai->ai_addr = (struct sockaddr *)sa;
    return ai;
}

/* The result of a lookup, from the addresses the resolver answered: lwIP's own list, one
 * block per non-zero address (one for 0.0.0.0), the canonical name on the first. */
static int gai_build(const char *node, int port, const struct addrinfo *hints,
                     const ip_addr_t *addr, struct addrinfo **res)
{
    const size_t namelen = strlen(node);
    const ip_addr_t zero = { 0 };
    struct addrinfo *head = NULL, *tail = NULL;
    unsigned count = 0;
    for (unsigned i = 0; i < DNS_MAX_HOST_IP; i++)
        if (!ip_addr_cmp(&zero, &addr[i])) count++;

    if (count == 0) {
        *res = gai_entry(addr[0], node, namelen, port, hints, true);
        return *res ? 0 : EAI_MEMORY;
    }
    for (unsigned i = 0; i < DNS_MAX_HOST_IP; i++) {
        if (ip_addr_cmp(&zero, &addr[i])) continue;
        struct addrinfo *ai = gai_entry(addr[i], node, namelen, port, hints, i == 0);
        if (!ai) {
            lwip_freeaddrinfo(head);
            return EAI_MEMORY;
        }
        if (tail) tail->ai_next = ai;
        else head = ai;
        tail = ai;
    }
    *res = head;
    return 0;
}

int duneos_sock_getaddrinfo(const char *node, const char *service,
                            const struct addrinfo *hints, struct addrinfo **res)
{
    if (!duneos_net_stack_up()) return EAI_FAIL;
    if (!res) return EAI_FAIL;
    *res = NULL;
    int port;
    int rc = gai_precheck(node, service, hints, &port);
    if (rc != 0) return rc;
    duneos_supervisor_io_enter();
    if (node && node[0] && !(hints && (hints->ai_flags & AI_NUMERICHOST))) {
        ip_addr_t addr[DNS_MAX_HOST_IP];
        rc = dns_lookup(node, hints, addr);
        if (rc == 0) rc = gai_build(node, port, hints, addr, res);
    } else {
        rc = lwip_getaddrinfo(node, service, hints, res);
    }
    /* Recorded before the section ends: its end is a safe point, and a stop there would
     * leave a result nobody owns. */
    if (rc == 0 && *res && !ainfo_track(osal_task_current(), *res)) {
        lwip_freeaddrinfo(*res);
        *res = NULL;
        rc = EAI_MEMORY;
    }
    duneos_supervisor_io_leave();
    return rc;
}

void duneos_sock_freeaddrinfo(struct addrinfo *ai)
{
    if (!ai || !ainfo_untrack(ai)) return;
    duneos_supervisor_io_enter();
    lwip_freeaddrinfo(ai);
    duneos_supervisor_io_leave();
}

int duneos_sock_task_reap(const void *task)
{
    int freed = 0;
    for (int i = 0; i < AINFO_MAX; i++) {
        struct addrinfo *list = NULL;
        osal_critical_enter(&s_ainfo_lock);
        if (s_ainfo[i].list && s_ainfo[i].owner == task) {
            list = s_ainfo[i].list;
            s_ainfo[i].list = NULL;
        }
        osal_critical_exit(&s_ainfo_lock);
        if (list) {
            lwip_freeaddrinfo(list);
            freed++;
        }
    }
    return freed + netdev_task_reap(task);
}
