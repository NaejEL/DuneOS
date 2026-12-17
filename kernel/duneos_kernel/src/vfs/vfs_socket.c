#include "duneos/vfs_socket.h"

#include <errno.h>
#include <string.h>
#include <sys/stat.h>

#include "lwip/api.h"
#include "lwip/priv/sockets_priv.h"

#include "duneos/vfs_posix.h"
#include "duneos/vfs_wait.h"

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

static void hook(int h)
{
    struct lwip_sock *sk = lwip_socket_dbg_get_socket(h);
    struct netconn *c = sk ? sk->conn : NULL;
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

static int sk_close(void *ctx, int h)
{
    (void)ctx;
    return lwip_close(h) < 0 ? fail() : 0;
}

static ssize_t sk_read(void *ctx, int h, void *buf, size_t n)
{
    (void)ctx;
    ssize_t rc = lwip_read(h, buf, n);
    return rc < 0 ? fail() : rc;
}

static ssize_t sk_write(void *ctx, int h, const void *buf, size_t n)
{
    (void)ctx;
    ssize_t rc = lwip_write(h, buf, n);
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

static int sk_ioctl(void *ctx, int h, int cmd, void *arg)
{
    (void)ctx;
    int rc = lwip_ioctl(h, cmd, arg);
    return rc < 0 ? fail() : rc;
}

/* lwip_poll with a zero timeout only scans the socket's counters: it never
 * blocks and never takes a select entry. */
static int sk_poll(void *ctx, int h, uint32_t kinds)
{
    (void)ctx;
    struct pollfd p = { .fd = h, .events = 0, .revents = 0 };
    if (kinds & DUNEOS_VFS_WAIT_READ)  p.events |= POLLIN;
    if (kinds & DUNEOS_VFS_WAIT_WRITE) p.events |= POLLOUT;

    int rc = lwip_poll(&p, 1, 0);
    if (p.revents & POLLNVAL) return -EBADF;
    if (rc < 0) return fail();

    uint32_t ready = 0;
    if (p.revents & (POLLIN | POLLHUP)) ready |= DUNEOS_VFS_WAIT_READ;
    if (p.revents & POLLOUT)            ready |= DUNEOS_VFS_WAIT_WRITE;
    if (p.revents & POLLERR)            ready |= DUNEOS_VFS_WAIT_EXCEPT;
    return (int)ready;
}

const duneos_vfs_backend_t duneos_vfs_socket_backend = {
    .name  = "lwip socket",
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
    int fd = duneos_vfs_adopt(duneos_vfs_get(), &duneos_vfs_socket_backend, NULL, h);
    if (fd < 0) {
        errno = -fd;
        return -1;
    }
    return fd;
}

static int handle_of(int fd)
{
    int h = duneos_vfs_handle_of(duneos_vfs_get(), fd, &duneos_vfs_socket_backend);
    if (h < 0) errno = -h;
    return h;
}

int duneos_sock_socket(int domain, int type, int protocol)
{
    int h = lwip_socket(domain, type, protocol);
    return h < 0 ? -1 : adopt(h);
}

int duneos_sock_accept(int s, struct sockaddr *addr, socklen_t *addrlen)
{
    int h = handle_of(s);
    if (h < 0) return -1;
    int nh = lwip_accept(h, addr, addrlen);
    return nh < 0 ? -1 : adopt(nh);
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

int duneos_sock_connect(int s, const struct sockaddr *name, socklen_t namelen)
{
    int h = handle_of(s);
    return h < 0 ? -1 : lwip_connect(h, name, namelen);
}

ssize_t duneos_sock_send(int s, const void *data, size_t size, int flags)
{
    int h = handle_of(s);
    return h < 0 ? -1 : lwip_send(h, data, size, flags);
}

ssize_t duneos_sock_recv(int s, void *mem, size_t len, int flags)
{
    int h = handle_of(s);
    return h < 0 ? -1 : lwip_recv(h, mem, len, flags);
}

ssize_t duneos_sock_sendto(int s, const void *data, size_t size, int flags,
                           const struct sockaddr *to, socklen_t tolen)
{
    int h = handle_of(s);
    return h < 0 ? -1 : lwip_sendto(h, data, size, flags, to, tolen);
}

ssize_t duneos_sock_recvfrom(int s, void *mem, size_t len, int flags,
                             struct sockaddr *from, socklen_t *fromlen)
{
    int h = handle_of(s);
    return h < 0 ? -1 : lwip_recvfrom(h, mem, len, flags, from, fromlen);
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
    return h < 0 ? -1 : lwip_getsockopt(h, level, optname, optval, optlen);
}

int duneos_sock_shutdown(int s, int how)
{
    int h = handle_of(s);
    return h < 0 ? -1 : lwip_shutdown(h, how);
}
