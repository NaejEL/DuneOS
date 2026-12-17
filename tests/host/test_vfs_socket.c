/*
 * test_vfs_socket.c — VFS-NATIVE-01 S3: the SHIPPED socket bridge (vfs_socket.c)
 * on the real dispatch, fd table and wait queues, over a fake lwIP
 * (stubs/lwip, functions below). The fake mimics what the bridge relies on: each
 * socket's netconn calls its callback on a state change, lwip_poll(…, 0) only
 * scans, an accepted connection inherits its listener's callback.
 *
 * Covered: socket() and accept() return native fds, a full table releases the
 * lwIP socket, one select() waits on a device and a socket together (either wakes
 * it, read and write readiness), a stop request ends the wait, a killed app's
 * sockets are reclaimed by closing its fds, and a wait allocates nothing.
 */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <semaphore.h>
#include <stdlib.h>
#include <string.h>
#include <netinet/in.h>
#include <sys/stat.h>
#include <unistd.h>

#include "lwip/api.h"
#include "lwip/priv/sockets_priv.h"
#include "duneos/vfs_posix.h"
#include "duneos/vfs_socket.h"
#include "tassert.h"

/* tests/host/Makefile links this suite with --wrap on the allocator. */
static unsigned long heap_calls;
void *__real_malloc(size_t n);
void *__real_calloc(size_t n, size_t m);
void *__real_realloc(void *p, size_t n);
void *__wrap_malloc(size_t n)           { heap_calls++; return __real_malloc(n); }
void *__wrap_calloc(size_t n, size_t m) { heap_calls++; return __real_calloc(n, m); }
void *__wrap_realloc(void *p, size_t n) { heap_calls++; return __real_realloc(p, n); }

/* ---- the fake lwIP ---------------------------------------------------------- */

#define SOCKET_OFFSET 56
#define NSOCK         8

typedef struct {
    bool           used;
    struct netconn conn;
    volatile bool  rcv, snd, err;
    int            pending;       /* connections waiting to be accepted */
    int            last_fcntl_cmd;
} fsock_t;

static fsock_t  fs[NSOCK];
static unsigned fake_closes;
static unsigned lwip_own_cb_calls;

static fsock_t *sock_of(int h)
{
    return (h >= SOCKET_OFFSET && h < SOCKET_OFFSET + NSOCK && fs[h - SOCKET_OFFSET].used)
               ? &fs[h - SOCKET_OFFSET] : NULL;
}

/* lwIP's event_callback: keeps the counters select and poll read. */
static void lwip_own_cb(struct netconn *c, enum netconn_evt e, u16_t len)
{
    (void)len;
    fsock_t *s = sock_of(c->callback_arg.socket);
    lwip_own_cb_calls++;
    if (!s) return;
    switch (e) {
    case NETCONN_EVT_RCVPLUS:   s->rcv = true;  break;
    case NETCONN_EVT_RCVMINUS:  s->rcv = false; break;
    case NETCONN_EVT_SENDPLUS:  s->snd = true;  break;
    case NETCONN_EVT_SENDMINUS: s->snd = false; break;
    case NETCONN_EVT_ERROR:     s->err = true;  break;
    }
}

/* What lwIP's API_EVENT does. */
static void fire(int h, enum netconn_evt e)
{
    fsock_t *s = sock_of(h);
    if (s && s->conn.callback) s->conn.callback(&s->conn, e, 0);
}

static int new_socket(netconn_callback cb)
{
    for (int i = 0; i < NSOCK; i++) {
        if (fs[i].used) continue;
        memset(&fs[i], 0, sizeof(fs[i]));
        fs[i].used = true;
        fs[i].conn.callback = cb;
        fs[i].conn.callback_arg.socket = SOCKET_OFFSET + i;
        return SOCKET_OFFSET + i;
    }
    errno = ENFILE;
    return -1;
}

int lwip_socket(int domain, int type, int protocol)
{
    (void)domain; (void)type; (void)protocol;
    return new_socket(lwip_own_cb);
}

struct lwip_sock *lwip_socket_dbg_get_socket(int fd)
{
    static struct lwip_sock view[NSOCK];
    fsock_t *s = sock_of(fd);
    if (!s) return NULL;
    view[fd - SOCKET_OFFSET].conn = &s->conn;
    return &view[fd - SOCKET_OFFSET];
}

int lwip_accept(int h, struct sockaddr *addr, socklen_t *len)
{
    (void)addr; (void)len;
    fsock_t *l = sock_of(h);
    if (!l) { errno = EBADF; return -1; }
    if (l->pending <= 0) { errno = EAGAIN; return -1; }
    l->pending--;
    int nh = new_socket(l->conn.callback);   /* lwIP's netconn_alloc inherits it */
    if (nh >= 0) sock_of(nh)->snd = true;
    return nh;
}

int lwip_connect(int h, const struct sockaddr *n, socklen_t l)
{
    (void)n; (void)l;
    if (!sock_of(h)) { errno = EBADF; return -1; }
    fire(h, NETCONN_EVT_SENDPLUS);
    return 0;
}

int lwip_bind(int h, const struct sockaddr *n, socklen_t l)   { (void)n; (void)l; return sock_of(h) ? 0 : -1; }
int lwip_listen(int h, int b)                                 { (void)b; return sock_of(h) ? 0 : -1; }
ssize_t lwip_send(int h, const void *d, size_t n, int f)      { (void)d; (void)f; return sock_of(h) ? (ssize_t)n : -1; }
ssize_t lwip_recv(int h, void *m, size_t n, int f)            { (void)m; (void)n; (void)f; return sock_of(h) ? 0 : -1; }
ssize_t lwip_sendto(int h, const void *d, size_t n, int f, const struct sockaddr *t, socklen_t tl)
{ (void)d; (void)f; (void)t; (void)tl; return sock_of(h) ? (ssize_t)n : -1; }
ssize_t lwip_recvfrom(int h, void *m, size_t n, int f, struct sockaddr *fr, socklen_t *fl)
{ (void)m; (void)n; (void)f; (void)fr; (void)fl; return sock_of(h) ? 0 : -1; }
int lwip_setsockopt(int h, int l, int o, const void *v, socklen_t n) { (void)l; (void)o; (void)v; (void)n; return sock_of(h) ? 0 : -1; }
int lwip_getsockopt(int h, int l, int o, void *v, socklen_t *n)      { (void)l; (void)o; (void)v; (void)n; return sock_of(h) ? 0 : -1; }
int lwip_shutdown(int h, int how)                                    { (void)how; return sock_of(h) ? 0 : -1; }

int lwip_close(int h)
{
    fsock_t *s = sock_of(h);
    if (!s) { errno = EBADF; return -1; }
    s->used = false;
    fake_closes++;
    return 0;
}

ssize_t lwip_read(int h, void *m, size_t n)
{
    fsock_t *s = sock_of(h);
    if (!s) { errno = EBADF; return -1; }
    if (!s->rcv) { errno = EAGAIN; return -1; }
    s->rcv = false;
    if (n > 3) n = 3;
    memcpy(m, "abc", n);
    return (ssize_t)n;
}

ssize_t lwip_write(int h, const void *d, size_t n)
{
    (void)d;
    if (!sock_of(h)) { errno = EBADF; return -1; }
    return (ssize_t)n;
}

int lwip_fcntl(int h, int cmd, int val)
{
    fsock_t *s = sock_of(h);
    (void)val;
    if (!s) { errno = EBADF; return -1; }
    s->last_fcntl_cmd = cmd;
    return 0;
}

int lwip_ioctl(int h, long cmd, void *arg)
{
    (void)cmd; (void)arg;
    return sock_of(h) ? 0 : -1;
}

int lwip_poll(struct pollfd *p, nfds_t n, int timeout)
{
    CHECK_INT(n, 1);
    CHECK_INT(timeout, 0);          /* the bridge must never block in lwIP */
    fsock_t *s = sock_of(p->fd);
    p->revents = 0;
    if (!s) { p->revents = POLLNVAL; return -1; }
    if ((p->events & POLLIN) && s->rcv) p->revents |= POLLIN;
    if ((p->events & POLLOUT) && s->snd) p->revents |= POLLOUT;
    if (s->err) p->revents |= POLLERR;
    return p->revents != 0;
}

/* ---- a device-like backend, for the mixed waits ----------------------------- */

static volatile uint32_t dev_ready;
static int dev_next;
static int dev_closes;

static int dv_open(void *c, const char *p, int f, int m) { (void)c; (void)p; (void)f; (void)m; return dev_next++; }
static int dv_close(void *c, int h) { (void)c; (void)h; dev_closes++; return 0; }
static int dv_poll(void *c, int h, uint32_t k) { (void)c; (void)h; return (int)(dev_ready & k); }

static const duneos_vfs_backend_t devb = { .name = "dev", .open = dv_open,
                                           .close = dv_close, .poll = dv_poll };

static bool all_handles(int h, void *c) { (void)h; (void)c; return true; }

/* ---- the instance the bridge reaches --------------------------------------- */

static duneos_vfs_t g_v;

duneos_vfs_t *duneos_vfs_get(void)
{
    return &g_v;
}

static void reset(void)
{
    for (int i = 0; i < NSOCK; i++) fs[i].used = false;
    duneos_vfs_core_init(&g_v);
    CHECK_INT(duneos_vfs_mount(&g_v.mounts, "/dev", &devb, NULL), 0);
    CHECK_INT(duneos_vfs_waits_init(&g_v), 0);
    dev_ready = 0;
    dev_next = 1;
    fake_closes = 0;
    dev_closes = 0;
}

static struct sockaddr_in any_addr;

static int mksock(void)
{
    int fd = duneos_sock_socket(AF_INET, SOCK_STREAM, 0);
    CHECK(fd >= 0);
    return fd;
}

/* ---- ownership and reclaim ---------------------------------------------------- */

static void test_socket_and_accept_return_native_fds(void)
{
    reset();
    int a = mksock();
    int b = mksock();
    CHECK(a >= 0 && a < DUNEOS_VFS_FD_MAX);
    CHECK(b >= 0 && b < DUNEOS_VFS_FD_MAX && b != a);
    CHECK(a < SOCKET_OFFSET);                   /* the native number, not lwIP's */
    CHECK_INT(duneos_vfs_handle_of(&g_v, a, &duneos_vfs_socket_backend), SOCKET_OFFSET);
    CHECK_INT(duneos_vfs_handle_of(&g_v, b, &duneos_vfs_socket_backend), SOCKET_OFFSET + 1);

    fs[0].pending = 1;
    int c = duneos_sock_accept(a, NULL, NULL);
    CHECK(c >= 0 && c != a && c != b);
    CHECK_INT(duneos_vfs_handle_of(&g_v, c, &duneos_vfs_socket_backend), SOCKET_OFFSET + 2);
    CHECK_INT(duneos_sock_accept(a, NULL, NULL), -1);
    CHECK_INT(errno, EAGAIN);

    CHECK_INT(duneos_vfs_close(&g_v, a), 0);
    CHECK_INT(fake_closes, 1);
    CHECK_INT(duneos_vfs_close(&g_v, a), -EBADF);
}

static void test_a_file_fd_is_not_a_socket(void)
{
    reset();
    int dev = duneos_vfs_open(&g_v, "/dev/x", O_RDWR, 0);
    CHECK(dev >= 0);
    CHECK_INT(duneos_sock_bind(dev, (struct sockaddr *)&any_addr, sizeof(any_addr)), -1);
    CHECK_INT(errno, EBADF);
    CHECK_INT(duneos_sock_accept(dev, NULL, NULL), -1);
    CHECK_INT(errno, EBADF);
    CHECK_INT(duneos_sock_send(99, "x", 1, 0), -1);
    CHECK_INT(errno, EBADF);
}

static void test_a_full_table_releases_the_lwip_socket(void)
{
    reset();
    while (duneos_vfs_fd_count(&g_v.fds) < DUNEOS_VFS_FD_MAX)
        CHECK(duneos_vfs_open(&g_v, "/dev/x", O_RDONLY, 0) >= 0);
    CHECK_INT(duneos_sock_socket(AF_INET, SOCK_STREAM, 0), -1);
    CHECK_INT(errno, EMFILE);
    CHECK_INT(fake_closes, 1);                  /* the lwIP socket went back */
    CHECK(!fs[0].used);
}

/* AC17: an app that leaves 3 sockets open is reclaimed when it is killed, ten
 * times over — the supervisor closes every fd of its fd_mask through close(). */
static void test_a_killed_apps_sockets_are_reclaimed(void)
{
    reset();
    int base = duneos_vfs_fd_count(&g_v.fds);
    for (int run = 0; run < 10; run++) {
        int fds[3];
        for (int i = 0; i < 3; i++) fds[i] = mksock();
        CHECK_INT(duneos_vfs_fd_count(&g_v.fds), base + 3);
        for (int i = 0; i < 3; i++) CHECK_INT(duneos_vfs_close(&g_v, fds[i]), 0);
        CHECK_INT(duneos_vfs_fd_count(&g_v.fds), base);
    }
    CHECK_INT(fake_closes, 30);
    for (int i = 0; i < NSOCK; i++) CHECK(!fs[i].used);
}

static void test_the_fd_calls_reach_lwip(void)
{
    reset();
    int fd = mksock();
    struct stat st;
    CHECK_INT(duneos_vfs_fstat(&g_v, fd, &st), 0);
    CHECK(S_ISSOCK(st.st_mode));
    CHECK_INT(duneos_vfs_write(&g_v, fd, "hello", 5), 5);
    char buf[8];
    CHECK_INT(duneos_vfs_read(&g_v, fd, buf, sizeof(buf)), -EAGAIN);
    fire(SOCKET_OFFSET, NETCONN_EVT_RCVPLUS);
    CHECK_INT(duneos_vfs_read(&g_v, fd, buf, sizeof(buf)), 3);
    CHECK(memcmp(buf, "abc", 3) == 0);
    CHECK_INT(duneos_vfs_fcntl(&g_v, fd, F_SETFL, O_NONBLOCK), 0);
    CHECK_INT(fs[0].last_fcntl_cmd, F_SETFL);
    int dup = duneos_vfs_fcntl(&g_v, fd, F_DUPFD, 10);
    CHECK(dup >= 10);
    CHECK_INT(duneos_vfs_close(&g_v, fd), 0);
    CHECK_INT(fake_closes, 0);                  /* the dup still names it */
    CHECK_INT(duneos_vfs_close(&g_v, dup), 0);
    CHECK_INT(fake_closes, 1);
}

/* ---- readiness --------------------------------------------------------------- */

static int sel(int fd, bool want_r, bool want_w, bool want_e, const struct timeval *tv)
{
    fd_set r, w, e;
    struct timeval t;
    FD_ZERO(&r); FD_ZERO(&w); FD_ZERO(&e);
    if (want_r) FD_SET(fd, &r);
    if (want_w) FD_SET(fd, &w);
    if (want_e) FD_SET(fd, &e);
    if (tv) t = *tv;
    return duneos_vfs_select(&g_v, fd + 1, want_r ? &r : NULL, want_w ? &w : NULL,
                             want_e ? &e : NULL, tv ? &t : NULL);
}

static void test_poll_reports_each_kind_for_a_socket(void)
{
    reset();
    int fd = mksock();
    struct timeval zero = { 0, 0 };
    CHECK_INT(sel(fd, true, true, true, &zero), 0);

    CHECK_INT(duneos_sock_connect(fd, (struct sockaddr *)&any_addr, sizeof(any_addr)), 0);
    CHECK_INT(sel(fd, true, true, false, &zero), 1);       /* POLLOUT: connected */
    CHECK_INT(sel(fd, true, false, false, &zero), 0);

    fire(SOCKET_OFFSET, NETCONN_EVT_RCVPLUS);
    CHECK_INT(sel(fd, true, true, false, &zero), 2);

    fire(SOCKET_OFFSET, NETCONN_EVT_ERROR);
    CHECK_INT(sel(fd, false, false, true, &zero), 1);
}

static void test_a_closed_socket_is_ebadf(void)
{
    reset();
    int fd = mksock();
    fs[0].used = false;                          /* lwIP lost it under us */
    struct timeval zero = { 0, 0 };
    CHECK_INT(sel(fd, true, false, false, &zero), -EBADF);
}

/* A wake-up that never comes fails the check after this long instead of hanging. */
static const struct timeval PATIENCE = { 3, 0 };

typedef struct { int h; enum netconn_evt evt; useconds_t delay; } event_t;

static void *fire_later(void *raw)
{
    event_t *ev = raw;
    usleep(ev->delay);
    fire(ev->h, ev->evt);
    return NULL;
}

static void test_an_incoming_event_wakes_a_blocked_select(void)
{
    reset();
    int fd = mksock();
    event_t ev = { SOCKET_OFFSET, NETCONN_EVT_RCVPLUS, 30000 };
    pthread_t th;
    pthread_create(&th, NULL, fire_later, &ev);
    CHECK_INT(sel(fd, true, false, false, &PATIENCE), 1);
    pthread_join(th, NULL);
    CHECK_INT(duneos_vfs_wait_active(&g_v.waits), 0);
    CHECK(lwip_own_cb_calls > 0);               /* lwIP's own callback still ran first */
}

static void test_connect_completing_wakes_a_write_wait(void)
{
    reset();
    int fd = mksock();
    event_t ev = { SOCKET_OFFSET, NETCONN_EVT_SENDPLUS, 30000 };
    pthread_t th;
    pthread_create(&th, NULL, fire_later, &ev);
    CHECK_INT(sel(fd, false, true, false, &PATIENCE), 1);
    pthread_join(th, NULL);
}

static void test_a_socket_event_for_another_fd_does_not_wake(void)
{
    reset();
    int a = mksock();
    int b = mksock();
    (void)b;
    event_t ev = { SOCKET_OFFSET + 1, NETCONN_EVT_RCVPLUS, 10000 };
    pthread_t th;
    pthread_create(&th, NULL, fire_later, &ev);
    struct timeval tv = { 0, 80000 };
    CHECK_INT(sel(a, true, false, false, &tv), 0);
    pthread_join(th, NULL);
}

static void test_an_accepted_connection_keeps_the_hook(void)
{
    reset();
    int l = mksock();
    fs[0].pending = 1;
    int c = duneos_sock_accept(l, NULL, NULL);
    CHECK(c >= 0);
    event_t ev = { SOCKET_OFFSET + 1, NETCONN_EVT_RCVPLUS, 30000 };
    pthread_t th;
    pthread_create(&th, NULL, fire_later, &ev);
    CHECK_INT(sel(c, true, false, false, &PATIENCE), 1);
    pthread_join(th, NULL);
}

/* ---- one wait over a device and a socket ---------------------------------------- */

typedef struct { int dev_fd; int sock_fd; } mixed_t;

static int mixed_select(const mixed_t *m, const struct timeval *tv, fd_set *r)
{
    int nfds = (m->dev_fd > m->sock_fd ? m->dev_fd : m->sock_fd) + 1;
    struct timeval t;
    FD_ZERO(r);
    FD_SET(m->dev_fd, r);
    FD_SET(m->sock_fd, r);
    if (tv) t = *tv;
    return duneos_vfs_select(&g_v, nfds, r, NULL, NULL, tv ? &t : NULL);
}

static void *notify_dev_later(void *unused)
{
    (void)unused;
    usleep(30000);
    dev_ready = DUNEOS_VFS_WAIT_READ;
    duneos_vfs_notify(&g_v, &devb, all_handles, NULL, DUNEOS_VFS_WAIT_READ);
    return NULL;
}

static void test_one_select_waits_on_a_device_and_a_socket(void)
{
    reset();
    mixed_t m = { duneos_vfs_open(&g_v, "/dev/key", O_RDONLY, 0), mksock() };
    fd_set r;

    /* the device wins */
    pthread_t th;
    pthread_create(&th, NULL, notify_dev_later, NULL);
    CHECK_INT(mixed_select(&m, &PATIENCE, &r), 1);
    pthread_join(th, NULL);
    CHECK(FD_ISSET(m.dev_fd, &r) && !FD_ISSET(m.sock_fd, &r));
    dev_ready = 0;

    /* the socket wins */
    event_t ev = { SOCKET_OFFSET, NETCONN_EVT_RCVPLUS, 30000 };
    pthread_create(&th, NULL, fire_later, &ev);
    CHECK_INT(mixed_select(&m, &PATIENCE, &r), 1);
    pthread_join(th, NULL);
    CHECK(!FD_ISSET(m.dev_fd, &r) && FD_ISSET(m.sock_fd, &r));
    fs[0].rcv = false;

    /* neither: the timeout, never early */
    struct timeval tv = { 0, 40000 };
    CHECK_INT(mixed_select(&m, &tv, &r), 0);
    CHECK_INT(duneos_vfs_wait_active(&g_v.waits), 0);

    /* both ready at once */
    dev_ready = DUNEOS_VFS_WAIT_READ;
    fs[0].rcv = true;
    struct timeval zero = { 0, 0 };
    CHECK_INT(mixed_select(&m, &zero, &r), 2);
}

static void *wake_task_later(void *owner)
{
    usleep(30000);
    duneos_vfs_wake_task(&g_v, owner);
    return NULL;
}

static void test_a_stop_request_ends_a_socket_wait(void)
{
    reset();
    mixed_t m = { duneos_vfs_open(&g_v, "/dev/key", O_RDONLY, 0), mksock() };
    fd_set r;
    pthread_t th;
    pthread_create(&th, NULL, wake_task_later, osal_task_current());
    CHECK_INT(mixed_select(&m, &PATIENCE, &r), -EINTR);
    pthread_join(th, NULL);
    CHECK_INT(duneos_vfs_wait_active(&g_v.waits), 0);

    int solo = mksock();
    pthread_create(&th, NULL, wake_task_later, osal_task_current());
    CHECK_INT(sel(solo, true, false, false, &PATIENCE), -EINTR);
    pthread_join(th, NULL);
}

static void test_a_reaped_task_leaves_no_waiter_behind(void)
{
    reset();
    int fd = mksock();
    duneos_vfs_wait_set_t watch = { 0 };
    watch.mask[0] = (uint64_t)1 << fd;
    int dead;
    CHECK(duneos_vfs_wait_begin(&g_v.waits, &dead, &watch) >= 0);
    CHECK_INT(duneos_vfs_reap_task(&g_v, &dead), 1);
    fire(SOCKET_OFFSET, NETCONN_EVT_RCVPLUS);         /* nobody to wake, nothing to fault */
    CHECK_INT(duneos_vfs_wait_active(&g_v.waits), 0);
}

/* ---- no heap per wait ------------------------------------------------------------ */

static sem_t       go;
static volatile int helper_stop;
static int         helper_h;

static void *helper(void *unused)
{
    (void)unused;
    for (;;) {
        sem_wait(&go);
        if (helper_stop) return NULL;
        usleep(100);
        fire(helper_h, NETCONN_EVT_RCVPLUS);
    }
}

static void test_a_wait_allocates_nothing(void)
{
    reset();
    int fd = mksock();
    helper_h = SOCKET_OFFSET;
    sem_init(&go, 0, 0);
    pthread_t th;
    pthread_create(&th, NULL, helper, NULL);

    unsigned long before = heap_calls;
    struct timeval tv = { 0, 1000 };
    for (int i = 0; i < 1000; i++) CHECK_INT(sel(fd, true, false, false, &tv), 0);
    char buf[4];
    for (int i = 0; i < 200; i++) {
        sem_post(&go);
        CHECK_INT(sel(fd, true, false, false, &PATIENCE), 1);
        CHECK_INT(duneos_vfs_read(&g_v, fd, buf, sizeof(buf)), 3);
    }
    CHECK_INT(heap_calls - before, 0);

    helper_stop = 1;
    sem_post(&go);
    pthread_join(th, NULL);
    sem_destroy(&go);
}

int main(void)
{
    any_addr.sin_family = AF_INET;
    test_socket_and_accept_return_native_fds();
    test_a_file_fd_is_not_a_socket();
    test_a_full_table_releases_the_lwip_socket();
    test_a_killed_apps_sockets_are_reclaimed();
    test_the_fd_calls_reach_lwip();
    test_poll_reports_each_kind_for_a_socket();
    test_a_closed_socket_is_ebadf();
    test_an_incoming_event_wakes_a_blocked_select();
    test_connect_completing_wakes_a_write_wait();
    test_a_socket_event_for_another_fd_does_not_wake();
    test_an_accepted_connection_keeps_the_hook();
    test_one_select_waits_on_a_device_and_a_socket();
    test_a_stop_request_ends_a_socket_wait();
    test_a_reaped_task_leaves_no_waiter_behind();
    test_a_wait_allocates_nothing();
    return t_report("test_vfs_socket");
}
