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
 *
 * POSIX-06: getsockname, getpeername, sendmsg and recvmsg (and their ENOTSOCK),
 * a blocking recv, accept, connect or send that never waits inside lwIP and ends
 * with EINTR at a safe point, pointer validation on the buffers, the getaddrinfo
 * list tracked per task and released at reap, and socket() before the stack is up.
 *
 * Two tasks that read one socket, by any of the calls: one at a time inside lwIP.
 */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <semaphore.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <netinet/in.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "lwip/api.h"
#include "lwip/dns.h"
#include "lwip/memp.h"
#ifdef __SANITIZE_ADDRESS__
#include <sanitizer/asan_interface.h>

/* The suite leaks its fixtures by design; what it asserts is that a request is freed. */
const char *__asan_default_options(void)
{
    return "detect_leaks=0";
}
#endif
#include "lwip/priv/sockets_priv.h"
#include "lwip/lwip_sim.h"
#include "duneos/abi.h"
#include "duneos/klog.h"
#include "duneos/lwip_window.h"
#include "duneos/net.h"
#include "duneos/netdev.h"
#include "duneos/netmem.h"
#include "duneos/vfs_posix.h"
#include "duneos/supervisor_policy.h"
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

/* The semaphore calls of the lookup request are watched (--wrap in the Makefile): the test
 * holds the answering side between its claim of the request and its give. */
int  __real_osal_sem_give(osal_sem_t sem);
void __real_osal_sem_destroy(osal_sem_t sem);
static __thread bool t_answering;
static volatile bool g_in_give;
static void (*volatile g_before_give)(void);
#define DESTROYED_MAX 256
static osal_sem_t  g_destroyed[DESTROYED_MAX];
static unsigned    g_n_destroyed;
static bool        g_give_after_destroy;

static bool was_destroyed(osal_sem_t sem)
{
    for (unsigned i = 0; i < g_n_destroyed && i < DESTROYED_MAX; i++)
        if (g_destroyed[i] == sem) return true;
    return false;
}

int __wrap_osal_sem_give(osal_sem_t sem)
{
    if (t_answering && g_before_give) {
        g_in_give = true;
        g_before_give();
        if (was_destroyed(sem)) g_give_after_destroy = true;
    }
    return __real_osal_sem_give(sem);
}

void __wrap_osal_sem_destroy(osal_sem_t sem)
{
    if (g_n_destroyed < DESTROYED_MAX) g_destroyed[g_n_destroyed++] = sem;
    __real_osal_sem_destroy(sem);
}

/* ---- the fake lwIP ---------------------------------------------------------- */

#define SOCKET_OFFSET 56
#define NSOCK         20

typedef struct {
    bool           used;
    struct netconn conn;
    volatile bool  rcv, snd, err;
    int            pending;       /* connections waiting to be accepted */
    int            last_fcntl_cmd;
    bool           eof;
    bool           slow_connect;  /* a non-blocking connect answers EINPROGRESS */
    int            connect_err;   /* a connect that lwIP fails with this errno */
    int            io_err;        /* a send or receive that lwIP fails with this errno */
    int            so_error;
    int            type;
    int            rcvtimeo_ms;
    long           sndspace;      /* bytes lwIP takes before a send would block; -1: no limit */
    size_t         sent;
    uint8_t        rx[128];       /* a datagram the socket holds (raw ICMP): returned whole */
    size_t         rx_len;
    struct sockaddr_in rx_from;
    bool           rx_has_from;
} fsock_t;

/* Calls that would have waited inside lwIP on a semaphore no stop can wake. The
 * bridge must never make one. */
static unsigned in_lwip_waits;
static unsigned lwip_recv_calls, lwip_socket_calls, lwip_gai_calls;
static int      ai_live;
static char     msg_log[64];
static int      msg_log_len;

static fsock_t  fs[NSOCK];
static unsigned fake_closes;
static unsigned lwip_own_cb_calls;

/* lwip_window.c, which needs lwIP itself. */
static unsigned window_news, window_datas;
void duneos_window_new(struct netconn *conn)  { (void)conn; window_news++; }
void duneos_window_data(struct netconn *conn) { (void)conn; window_datas++; }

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
    (void)domain; (void)protocol;
    lwip_socket_calls++;
    int h = new_socket(lwip_own_cb);
    if (h >= 0) {
        sock_of(h)->type = type;
        sock_of(h)->sndspace = -1;
    }
    return h;
}

struct lwip_sock *lwip_socket_dbg_get_socket(int fd)
{
    static struct lwip_sock view[NSOCK];
    fsock_t *s = sock_of(fd);
    if (!s) return NULL;
    view[fd - SOCKET_OFFSET].conn = &s->conn;
    return &view[fd - SOCKET_OFFSET];
}

static unsigned accept_delay_us;                /* a slow accept, so that two can overlap */
static int      accept_inside, accept_inside_max;

static const void *accept_addr_seen;

int lwip_accept(int h, struct sockaddr *addr, socklen_t *len)
{
    accept_addr_seen = addr;
    if (addr && len) {
        struct sockaddr_in in = { .sin_family = AF_INET, .sin_port = htons(7) };
        memcpy(addr, &in, sizeof(in));
        *len = sizeof(in);
    }
    fsock_t *l = sock_of(h);
    if (!l) { errno = EBADF; return -1; }
    int now = __atomic_add_fetch(&accept_inside, 1, __ATOMIC_SEQ_CST);
    if (now > accept_inside_max) accept_inside_max = now;
    if (accept_delay_us) usleep(accept_delay_us);
    __atomic_sub_fetch(&accept_inside, 1, __ATOMIC_SEQ_CST);
    if (l->pending <= 0) {
        if (!l->conn.nonblocking) in_lwip_waits++;
        errno = EAGAIN;
        return -1;
    }
    l->pending--;
    int nh = new_socket(l->conn.callback);   /* lwIP's netconn_alloc inherits it */
    if (nh >= 0) {
        sock_of(nh)->snd = true;
        sock_of(nh)->sndspace = -1;
        sock_of(nh)->type = l->type;
    }
    return nh;
}

int lwip_connect(int h, const struct sockaddr *n, socklen_t l)
{
    (void)n; (void)l;
    fsock_t *s = sock_of(h);
    if (!s) { errno = EBADF; return -1; }
    if (s->connect_err) { errno = s->connect_err; return -1; }
    if (s->slow_connect) {
        if (!s->conn.nonblocking) in_lwip_waits++;
        errno = EINPROGRESS;
        return -1;
    }
    fire(h, NETCONN_EVT_SENDPLUS);
    return 0;
}

int lwip_bind(int h, const struct sockaddr *n, socklen_t l)   { (void)n; (void)l; return sock_of(h) ? 0 : -1; }
int lwip_listen(int h, int b)                                 { (void)b; return sock_of(h) ? 0 : -1; }
/* What a send takes: all of it, or what lwIP has room for. A send that finds none
 * answers EAGAIN, and counts as a wait inside lwIP unless it was asked not to. */
static ssize_t send_impl(int h, size_t n, int f)
{
    fsock_t *s = sock_of(h);
    if (!s) { errno = EBADF; return -1; }
    if (s->io_err) { errno = s->io_err; return -1; }
    size_t take = n;
    if (s->sndspace >= 0 && (size_t)s->sndspace < n) take = (size_t)s->sndspace;
    if (take == 0 && n > 0) {
        if (!(f & MSG_DONTWAIT) && !s->conn.nonblocking) in_lwip_waits++;
        errno = EAGAIN;
        return -1;
    }
    if (s->sndspace >= 0) s->sndspace -= (long)take;
    s->sent += take;
    return (ssize_t)take;
}

/* lwIP's side of a read: what it left over is one per socket, so two at once are the fault. */
static __thread unsigned t_sections;    /* the kernel sections this task has open */
static volatile bool g_hold_read;       /* a read stays inside until this is cleared */
static volatile bool g_endless;         /* a read leaves something to read */
static unsigned      g_reading, g_reading_max, g_read_outside;

static void read_inside(void)
{
    const unsigned n = __atomic_add_fetch(&g_reading, 1, __ATOMIC_SEQ_CST);
    if (n > g_reading_max) g_reading_max = n;
    if (!t_sections) g_read_outside++;
    if (g_endless) usleep(20);
    while (g_hold_read) usleep(200);
    __atomic_sub_fetch(&g_reading, 1, __ATOMIC_SEQ_CST);
}

static ssize_t recv_impl(int h, void *m, size_t n, int f)
{
    lwip_recv_calls++;
    fsock_t *s = sock_of(h);
    if (!s) { errno = EBADF; return -1; }
    read_inside();
    if (s->io_err) { errno = s->io_err; return -1; }
    if (s->eof) return 0;
    if (!s->rcv) {
        if (!(f & MSG_DONTWAIT) && !s->conn.nonblocking) in_lwip_waits++;
        errno = EAGAIN;
        return -1;
    }
    s->rcv = g_endless;
    if (s->rx_len > 0) {
        if (n > s->rx_len) n = s->rx_len;
        memcpy(m, s->rx, n);
        s->rx_len = 0;
        return (ssize_t)n;
    }
    if (n > 3) n = 3;
    memcpy(m, "abc", n);
    return (ssize_t)n;
}

ssize_t lwip_send(int h, const void *d, size_t n, int f)      { (void)d; return send_impl(h, n, f); }
ssize_t lwip_recv(int h, void *m, size_t n, int f)            { return recv_impl(h, m, n, f); }
ssize_t lwip_sendto(int h, const void *d, size_t n, int f, const struct sockaddr *t, socklen_t tl)
{ (void)d; (void)t; (void)tl; return send_impl(h, n, f); }
ssize_t lwip_recvfrom(int h, void *m, size_t n, int f, struct sockaddr *fr, socklen_t *fl)
{
    fsock_t *s = sock_of(h);
    ssize_t rc = recv_impl(h, m, n, f);
    if (rc >= 0 && s && s->rx_has_from && fr && fl && *fl >= sizeof(struct sockaddr_in)) {
        memcpy(fr, &s->rx_from, sizeof(struct sockaddr_in));
        *fl = sizeof(struct sockaddr_in);
    }
    return rc;
}

ssize_t lwip_sendmsg(int h, const struct msghdr *msg, int f)
{
    if (!sock_of(h)) { errno = EBADF; return -1; }
    (void)f;
    ssize_t total = 0;
    for (size_t i = 0; i < msg->msg_iovlen; i++) {
        memcpy(msg_log + msg_log_len, msg->msg_iov[i].iov_base, msg->msg_iov[i].iov_len);
        msg_log_len += (int)msg->msg_iov[i].iov_len;
        total += (ssize_t)msg->msg_iov[i].iov_len;
    }
    return total;
}

ssize_t lwip_recvmsg(int h, struct msghdr *msg, int f)
{
    fsock_t *s = sock_of(h);
    if (!s) { errno = EBADF; return -1; }
    read_inside();
    if (!s->rcv) {
        if (!(f & MSG_DONTWAIT) && !s->conn.nonblocking) in_lwip_waits++;
        errno = EAGAIN;
        return -1;
    }
    s->rcv = g_endless;
    ssize_t total = 0;
    const char *src = "hello";
    for (size_t i = 0; i < msg->msg_iovlen && total < 5; i++) {
        size_t take = msg->msg_iov[i].iov_len;
        if (take > (size_t)(5 - total)) take = (size_t)(5 - total);
        memcpy(msg->msg_iov[i].iov_base, src + total, take);
        total += (ssize_t)take;
    }
    if (msg->msg_name && msg->msg_namelen >= sizeof(struct sockaddr_in)) {
        struct sockaddr_in *a = msg->msg_name;
        memset(a, 0, sizeof(*a));
        a->sin_family = AF_INET;
        a->sin_port = htons(4002);
        msg->msg_namelen = sizeof(*a);
    }
    return total;
}

int lwip_getsockname(int h, struct sockaddr *a, socklen_t *l)
{
    if (!sock_of(h)) { errno = EBADF; return -1; }
    struct sockaddr_in in = { .sin_family = AF_INET, .sin_port = htons(4001) };
    in.sin_addr.s_addr = htonl(0x7f000001);
    memcpy(a, &in, sizeof(in));
    *l = sizeof(in);
    return 0;
}

int lwip_getpeername(int h, struct sockaddr *a, socklen_t *l)
{
    if (!sock_of(h)) { errno = EBADF; return -1; }
    struct sockaddr_in in = { .sin_family = AF_INET, .sin_port = htons(80) };
    in.sin_addr.s_addr = htonl(0x7f000001);
    memcpy(a, &in, sizeof(in));
    *l = sizeof(in);
    return 0;
}

static char     gai_node[300];
static int      gai_hint_flags;
static int      gai_hint_family;

int lwip_getaddrinfo(const char *n, const char *sv, const struct addrinfo *hi, struct addrinfo **res)
{
    (void)sv;
    lwip_gai_calls++;
    snprintf(gai_node, sizeof(gai_node), "%s", n ? n : "(null)");
    gai_hint_flags = hi ? hi->ai_flags : -1;
    gai_hint_family = hi ? hi->ai_family : -1;
    *res = memp_malloc(MEMP_NETDB);
    return 0;
}

void *memp_malloc(memp_t type)
{
    (void)type;
    ai_live++;
    return calloc(1, NETDB_ELEM_SIZE);
}

void memp_free(memp_t type, void *mem)
{
    (void)type;
    free(mem);
    ai_live--;
}

void lwip_freeaddrinfo(struct addrinfo *ai)
{
    while (ai) {
        struct addrinfo *next = ai->ai_next;
        memp_free(MEMP_NETDB, ai);
        ai = next;
    }
}

int lwip_setsockopt(int h, int l, int o, const void *v, socklen_t n) { (void)l; (void)o; (void)v; (void)n; return sock_of(h) ? 0 : -1; }
int lwip_getsockopt(int h, int l, int o, void *v, socklen_t *n)
{
    fsock_t *s = sock_of(h);
    (void)l;
    if (!s) { errno = EBADF; return -1; }
    if (o == SO_ERROR && *n >= sizeof(int)) { *(int *)v = s->so_error; s->so_error = 0; }
    else if (o == SO_TYPE && *n >= sizeof(int)) *(int *)v = s->type;
    else if ((o == SO_RCVTIMEO) && *n >= sizeof(struct timeval)) {
        struct timeval tv = { .tv_sec = s->rcvtimeo_ms / 1000, .tv_usec = (s->rcvtimeo_ms % 1000) * 1000 };
        memcpy(v, &tv, sizeof(tv));
    }
    return 0;
}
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
    return recv_impl(h, m, n, 0);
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
    if (!s) { errno = EBADF; return -1; }
    s->last_fcntl_cmd = cmd;
    if (cmd == F_GETFL) return s->conn.nonblocking ? O_NONBLOCK : 0;
    if (cmd == F_SETFL) s->conn.nonblocking = (val & O_NONBLOCK) != 0;
    return 0;
}

static long lwip_ioctl_last = -1;
static int  lwip_ioctl_calls;

int lwip_ioctl(int h, long cmd, void *arg)
{
    lwip_ioctl_last = cmd;
    lwip_ioctl_calls++;
    if (cmd == (long)FIONREAD && arg && sock_of(h)) {
        read_inside();
        *(int *)arg = sock_of(h)->rcv ? 3 : 0;
    }
    return sock_of(h) ? 0 : -1;
}

int lwip_poll(struct pollfd *p, nfds_t n, int timeout)
{
    CHECK_INT(n, 1);
    CHECK_INT(timeout, 0);          /* the bridge must never block in lwIP */
    fsock_t *s = sock_of(p->fd);
    p->revents = 0;
    if (!s) { p->revents = POLLNVAL; return -1; }
    if ((p->events & POLLIN) && (s->rcv || s->pending > 0)) p->revents |= POLLIN;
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


/* ---- the fake resolver (STOP-FORCE-01) ------------------------------------------------------ */

enum { DNS_NOW, DNS_LATER, DNS_FAILS };
static int            dns_mode;
static unsigned       dns_calls;
static int            dns_last_type = -1;
static size_t         dns_last_len;
static unsigned       dns_answer_count = 1;      /* addresses the fake resolver answers with */
#define DNS_PENDING_MAX 32
static struct { dns_found_callback cb; void *arg; } dns_waiting[DNS_PENDING_MAX];
static int            dns_n_waiting;
static pthread_mutex_t dns_lock = PTHREAD_MUTEX_INITIALIZER;

err_t dns_gethostbyname_addrtype(const char *name, ip_addr_t *addr, dns_found_callback found,
                                 void *arg, u8_t type)
{
    dns_calls++;
    dns_last_type = type;
    dns_last_len = strlen(name);
    lwip_sim_note(arg);
    if (dns_mode == DNS_FAILS) return ERR_VAL;
    if (dns_mode == DNS_NOW) {
        for (unsigned i = 0; i < dns_answer_count && i < DNS_MAX_HOST_IP; i++) {
            memset(&addr[i], 0, sizeof(addr[i]));
            addr[i].u_addr.ip4.addr = htonl(0x0a000001 + i);
        }
        return ERR_OK;
    }
    pthread_mutex_lock(&dns_lock);
    if (dns_n_waiting < DNS_PENDING_MAX) {
        dns_waiting[dns_n_waiting].cb = found;
        dns_waiting[dns_n_waiting].arg = arg;
        dns_n_waiting++;
    }
    pthread_mutex_unlock(&dns_lock);
    return ERR_INPROGRESS;
}

char *ipaddr_ntoa_r(const ip_addr_t *addr, char *buf, int buflen)
{
    return ip4addr_ntoa_r(ip_2_ip4(addr), buf, buflen);
}

/* The TCP/IP thread answers every request it still holds, once. */
static void dns_answer_all(bool ok)
{
    ip_addr_t a[DNS_MAX_HOST_IP];
    memset(a, 0, sizeof(a));
    for (unsigned i = 0; i < dns_answer_count && i < DNS_MAX_HOST_IP; i++)
        a[i].u_addr.ip4.addr = htonl(0x0a000002 + i);
    pthread_mutex_lock(&dns_lock);
    int n = dns_n_waiting;
    dns_n_waiting = 0;
    pthread_mutex_unlock(&dns_lock);
    for (int i = 0; i < n; i++) dns_waiting[i].cb("x", ok ? a : NULL, dns_waiting[i].arg);
}

/* The supervisor and the network driver, as far as the bridge reaches them. */
static volatile bool g_signal;          /* a stop or a signal waits at the next safe point */
static bool          g_stack_up = true;
static unsigned      signal_points;

static volatile bool g_stop_pending;    /* a stop is requested and not yet delivered */
static volatile bool g_leave_delivers;  /* a section's end delivers a handled signal */
static unsigned      g_sections;

void duneos_supervisor_io_enter(void)
{
    __atomic_add_fetch(&g_sections, 1, __ATOMIC_RELAXED);
    t_sections++;
}

static __thread bool t_dies;            /* a forced stop: the task ends where its section does */

void duneos_supervisor_io_leave(void)
{
    __atomic_sub_fetch(&g_sections, 1, __ATOMIC_RELAXED);
    if (g_leave_delivers) g_stop_pending = false;
    if (--t_sections == 0 && t_dies) pthread_exit(NULL);
}

bool duneos_supervisor_stop_pending(void)
{
    return g_stop_pending;
}

static volatile bool g_overdue;         /* the grace of a delivered stop is over */

bool duneos_supervisor_stop_overdue(void)
{
    return g_overdue;
}

bool duneos_supervisor_signal_point(void)
{
    signal_points++;
    if (!g_signal) return false;
    g_signal = false;
    return true;
}

bool duneos_supervisor_check_app_writable_ptr(const void *p, size_t len)
{
    (void)len;
    return (uintptr_t)p >= 0x1000;
}

bool duneos_supervisor_check_user_ptr(const void *p, size_t len)
{
    return duneos_supervisor_check_app_writable_ptr(p, len);
}

bool duneos_net_stack_up(void)
{
    return g_stack_up;
}

/* The interface ioctls judge the calling app's manifest: g_perms is what it holds. */
static unsigned g_perms = ~0u;
static int      g_warns;

void klog_write(char level, const char *tag, const char *fmt, ...)
{
    (void)tag; (void)fmt;
    if (level == 'W' || level == 'w') g_warns++;
}

int duneos_supervisor_perm_permit(uint32_t perm, const char *what)
{
    (void)what;
    if ((perm & ~g_perms) == 0) return 0;
    klog_w("test", "denied");
    return -EPERM;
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
    g_signal = false;
    g_stack_up = true;
    in_lwip_waits = 0;
    lwip_recv_calls = 0;
    lwip_socket_calls = 0;
    lwip_gai_calls = 0;
    msg_log_len = 0;
    dns_mode = DNS_NOW;
    dns_answer_count = 1;
    dns_calls = 0;
    dns_n_waiting = 0;
    g_stop_pending = false;
    g_leave_delivers = false;
    g_overdue = false;
    dns_last_type = -1;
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
    fs[0].conn.nonblocking = true;                      /* a blocking accept would wait: see below */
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

/* The open-socket count of the network memory record follows every fd, including a
 * close that lwIP refuses: the fd is gone either way. */
static void test_the_netmem_socket_count_follows_every_close(void)
{
    reset();
    unsigned open0 = netmem_record()->sockets_open;
    int a = mksock();
    int b = mksock();
    CHECK_INT(netmem_record()->sockets_open, open0 + 2);
    CHECK_INT(duneos_vfs_close(&g_v, a), 0);
    CHECK_INT(netmem_record()->sockets_open, open0 + 1);
    fs[1].used = false;                          /* lwIP lost it: its close fails */
    CHECK(duneos_vfs_close(&g_v, b) != 0);
    CHECK_INT(netmem_record()->sockets_open, open0);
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
    CHECK_INT(duneos_vfs_fcntl(&g_v, fd, F_SETFL, O_NONBLOCK), 0);
    CHECK_INT(fs[0].last_fcntl_cmd, F_SETFL);
    CHECK_INT(duneos_vfs_read(&g_v, fd, buf, sizeof(buf)), -EAGAIN);
    fire(SOCKET_OFFSET, NETCONN_EVT_RCVPLUS);
    CHECK_INT(duneos_vfs_read(&g_v, fd, buf, sizeof(buf)), 3);
    CHECK(memcmp(buf, "abc", 3) == 0);
    CHECK_INT(in_lwip_waits, 0);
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


/* ---- POSIX-06: names, messages ----------------------------------------------- */

static int mkdev(void)
{
    int fd = duneos_vfs_open(&g_v, "/dev/x", O_RDWR, 0);
    CHECK(fd >= 0);
    return fd;
}

static void test_getsockname_and_getpeername(void)
{
    reset();
    int fd = mksock();
    struct sockaddr_in a;
    socklen_t len = sizeof(a);
    CHECK_INT(duneos_sock_getsockname(fd, (struct sockaddr *)&a, &len), 0);
    CHECK_INT(len, sizeof(a));
    CHECK_INT(ntohs(a.sin_port), 4001);
    CHECK_INT(ntohl(a.sin_addr.s_addr), 0x7f000001);

    len = sizeof(a);
    CHECK_INT(duneos_sock_getpeername(fd, (struct sockaddr *)&a, &len), 0);
    CHECK_INT(ntohs(a.sin_port), 80);

    int dev = mkdev();
    CHECK_INT(duneos_sock_getsockname(dev, (struct sockaddr *)&a, &len), -1);
    CHECK_INT(errno, ENOTSOCK);
    CHECK_INT(duneos_sock_getpeername(dev, (struct sockaddr *)&a, &len), -1);
    CHECK_INT(errno, ENOTSOCK);

    CHECK_INT(duneos_vfs_close(&g_v, fd), 0);
    CHECK_INT(duneos_sock_getsockname(fd, (struct sockaddr *)&a, &len), -1);
    CHECK_INT(errno, EBADF);
    CHECK_INT(duneos_sock_getpeername(fd, (struct sockaddr *)&a, &len), -1);
    CHECK_INT(errno, EBADF);
}

static void test_sendmsg_and_recvmsg(void)
{
    reset();
    int fd = mksock();

    char one[] = "ab", two[] = "cdef";
    struct iovec out[2] = { { one, 2 }, { two, 4 } };
    struct msghdr m = { .msg_iov = out, .msg_iovlen = 2 };
    CHECK_INT(duneos_sock_sendmsg(fd, &m, 0), 6);
    CHECK_INT(msg_log_len, 6);
    CHECK(memcmp(msg_log, "abcdef", 6) == 0);

    char b1[2], b2[8];
    struct iovec in[2] = { { b1, sizeof(b1) }, { b2, sizeof(b2) } };
    struct sockaddr_in from;
    struct msghdr r = { .msg_name = &from, .msg_namelen = sizeof(from),
                        .msg_iov = in, .msg_iovlen = 2 };
    fire(SOCKET_OFFSET, NETCONN_EVT_RCVPLUS);
    CHECK_INT(duneos_sock_recvmsg(fd, &r, 0), 5);
    CHECK(memcmp(b1, "he", 2) == 0);
    CHECK(memcmp(b2, "llo", 3) == 0);
    CHECK_INT(ntohs(from.sin_port), 4002);
    CHECK_INT(r.msg_namelen, sizeof(from));

    int dev = mkdev();
    CHECK_INT(duneos_sock_sendmsg(dev, &m, 0), -1);
    CHECK_INT(errno, ENOTSOCK);
    CHECK_INT(duneos_sock_recvmsg(dev, &r, 0), -1);
    CHECK_INT(errno, ENOTSOCK);

    struct iovec bad[1] = { { (void *)1, 4 } };
    struct msghdr bm = { .msg_iov = bad, .msg_iovlen = 1 };
    CHECK_INT(duneos_sock_sendmsg(fd, &bm, 0), -1);
    CHECK_INT(errno, EFAULT);
    CHECK_INT(duneos_sock_recvmsg(fd, &bm, 0), -1);
    CHECK_INT(errno, EFAULT);
}

/* ---- POSIX-06: buffers belong to the app ---------------------------------------- */

static void test_a_bad_buffer_is_efault_without_calling_lwip(void)
{
    reset();
    int fd = mksock();
    char ok[4];
    CHECK_INT(duneos_sock_recv(fd, (void *)1, 4, 0), -1);
    CHECK_INT(errno, EFAULT);
    CHECK_INT(duneos_sock_recvfrom(fd, (void *)1, 4, 0, NULL, NULL), -1);
    CHECK_INT(errno, EFAULT);
    CHECK_INT(duneos_sock_send(fd, (void *)1, 4, 0), -1);
    CHECK_INT(errno, EFAULT);
    CHECK_INT(duneos_sock_sendto(fd, (void *)1, 4, 0, NULL, 0), -1);
    CHECK_INT(errno, EFAULT);
    CHECK_INT(lwip_recv_calls, 0);
    CHECK_INT(fs[0].sent, 0);

    CHECK_INT(duneos_sock_send(fd, ok, 4, 0), 4);
    CHECK_INT(duneos_sock_recv(99, (void *)1, 4, 0), -1);   /* a bad fd still wins */
    CHECK_INT(errno, EBADF);
    CHECK_INT(duneos_sock_send(fd, NULL, 0, 0), 0);          /* nothing to validate */
}

/* ---- one reader of a socket at a time --------------------------------------------- */

static unsigned now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (unsigned)(ts.tv_sec * 1000u + ts.tv_nsec / 1000000u);
}

typedef enum { BY_RECV, BY_READ, BY_FROM, BY_MSG, BY_PEEK, BY_COUNT, READ_WAYS } read_way_t;
typedef struct { int fd; read_way_t way; int flags; bool dies; ssize_t rc; int err; unsigned ms; } read_t;

static ssize_t read_by(const read_t *r)
{
    char b[4];
    struct sockaddr_in from;
    socklen_t fl = sizeof(from);
    struct iovec v = { b, sizeof(b) };
    struct msghdr m = { .msg_iov = &v, .msg_iovlen = 1 };
    int n;
    switch (r->way) {
    case BY_READ:  return duneos_vfs_read(&g_v, r->fd, b, sizeof(b));
    case BY_FROM:  return duneos_sock_recvfrom(r->fd, b, sizeof(b), r->flags, (struct sockaddr *)&from, &fl);
    case BY_MSG:   return duneos_sock_recvmsg(r->fd, &m, r->flags);
    case BY_PEEK:  return duneos_sock_recv(r->fd, b, sizeof(b), r->flags | MSG_PEEK);
    case BY_COUNT: return duneos_vfs_ioctl(&g_v, r->fd, (int)FIONREAD, &n);
    default:       return duneos_sock_recv(r->fd, b, sizeof(b), r->flags);
    }
}

static void *read_once(void *arg)
{
    read_t *r = arg;
    t_dies = r->dies;
    const unsigned t0 = now_ms();
    r->rc = read_by(r);
    r->err = errno;
    r->ms = now_ms() - t0;
    return NULL;
}

static void *read_many(void *arg)
{
    read_t *r = arg;
    for (int i = 0; i < 300; i++)
        if (read_by(r) < 0) r->rc--;
    return NULL;
}

static void read_reset(void)
{
    reset();
    g_reading = g_reading_max = g_read_outside = 0;
    g_hold_read = g_endless = false;
}

/* A task inside lwIP's read of `fd`, until g_hold_read is cleared. */
static pthread_t hold_a_read(read_t *r, int fd)
{
    *r = (read_t){ .fd = fd };
    fs[0].rcv = true;
    g_hold_read = true;
    pthread_t t;
    pthread_create(&t, NULL, read_once, r);
    while (!__atomic_load_n(&g_reading, __ATOMIC_SEQ_CST)) usleep(100);
    return t;
}

static void test_two_reads_of_a_socket_never_overlap_in_lwip(void)
{
    for (int a = 0; a < READ_WAYS; a++) {
        for (int b = a; b < READ_WAYS; b++) {
            read_reset();
            int fd = mksock();
            fs[0].rcv = g_endless = true;
            read_t ra = { .fd = fd, .way = (read_way_t)a }, rb = { .fd = fd, .way = (read_way_t)b };
            pthread_t t;
            pthread_create(&t, NULL, read_many, &ra);
            read_many(&rb);
            pthread_join(t, NULL);
            CHECK(ra.rc == 0 && rb.rc == 0);
            CHECK_INT(g_reading_max, 1);
            CHECK_INT(g_read_outside, 0);
        }
    }
    CHECK_INT(in_lwip_waits, 0);
    CHECK_INT(g_sections, 0);
}

static void test_a_second_reader_waits_its_turn(void)
{
    read_t first;
    read_reset();
    int fd = mksock();
    pthread_t t = hold_a_read(&first, fd);
    read_t second = { .fd = fd, .flags = MSG_DONTWAIT };
    read_once(&second);                                         /* it does not wait: told so */
    CHECK(second.rc == -1 && second.err == EAGAIN && second.ms < DUNEOS_STOP_SLICE_MS);
    fs[0].conn.nonblocking = true;
    second = (read_t){ .fd = fd };
    read_once(&second);
    CHECK(second.rc == -1 && second.err == EAGAIN && second.ms < DUNEOS_STOP_SLICE_MS);
    fs[0].conn.nonblocking = false;

    fs[0].rcvtimeo_ms = 80;                                     /* the turn counts in the timeout */
    second = (read_t){ .fd = fd };
    read_once(&second);
    CHECK(second.rc == -1 && second.err == EAGAIN && second.ms >= 75 && second.ms < 80 + 3 * DUNEOS_STOP_SLICE_MS);
    fs[0].rcvtimeo_ms = 0;

    g_signal = true;                                            /* a stop ends the wait for it */
    second = (read_t){ .fd = fd };
    read_once(&second);
    CHECK(second.rc == -1 && second.err == EINTR);

    /* It waits, and what the first read left wakes it: lwIP raises no event for that. */
    pthread_t t2;
    second = (read_t){ .fd = fd };
    pthread_create(&t2, NULL, read_once, &second);
    while (duneos_vfs_wait_active(&g_v.waits) == 0) usleep(100);
    usleep(5000);
    g_endless = true;
    const unsigned t0 = now_ms();
    g_hold_read = false;
    pthread_join(t2, NULL);
    CHECK(second.rc == 3 && now_ms() - t0 < DUNEOS_STOP_SLICE_MS);
    pthread_join(t, NULL);
    CHECK_INT(first.rc, 3);
    CHECK_INT(g_reading_max, 1);
}

/* A task that is ended, by a stop or by force, is ended where its section does: the turn is free. */
static void test_a_reader_that_is_ended_gives_the_turn_back(void)
{
    read_t first;
    read_reset();
    int fd = mksock();
    pthread_t t = hold_a_read(&first, fd);
    g_hold_read = false;
    pthread_join(t, NULL);
    read_t dying = { .fd = fd, .dies = true, .rc = -7 };
    fs[0].rcv = g_endless = true;
    pthread_create(&t, NULL, read_once, &dying);
    pthread_join(t, NULL);
    CHECK_INT(dying.rc, -7);                                    /* it never came back from the call */
    read_t next = { .fd = fd, .flags = MSG_DONTWAIT };
    read_once(&next);
    CHECK_INT(next.rc, 3);
    CHECK_INT(g_sections, 0);
}

static void test_a_close_ends_the_wait_for_the_turn(void)
{
    read_t first, second;
    read_reset();
    int fd = mksock();
    pthread_t t = hold_a_read(&first, fd), t2;
    second = (read_t){ .fd = fd };
    pthread_create(&t2, NULL, read_once, &second);
    while (duneos_vfs_wait_active(&g_v.waits) == 0) usleep(100);
    CHECK_INT(duneos_vfs_close(&g_v, fd), 0);
    pthread_join(t2, NULL);
    CHECK(second.rc == -1 && second.err == EBADF && second.ms < 3 * DUNEOS_STOP_SLICE_MS);
    g_hold_read = false;
    pthread_join(t, NULL);
}

/* select() in one task, a read in another: what the read leaves over is announced. */
static void test_a_select_sees_what_another_tasks_read_leaves(void)
{
    read_t first;
    read_reset();
    int fd = mksock();
    pthread_t t = hold_a_read(&first, fd);
    fd_set set;
    FD_ZERO(&set);
    FD_SET(fd, &set);
    struct timeval none = { 0, 0 }, long_wait = { 2, 0 };
    CHECK_INT(duneos_vfs_select(&g_v, fd + 1, &set, NULL, NULL, &none), 0);
    g_endless = true;
    g_hold_read = false;
    FD_SET(fd, &set);
    const unsigned t0 = now_ms();
    CHECK_INT(duneos_vfs_select(&g_v, fd + 1, &set, NULL, NULL, &long_wait), 1);
    CHECK(now_ms() - t0 < 500);
    pthread_join(t, NULL);
    CHECK_INT(duneos_vfs_ioctl(&g_v, fd, (int)FIONREAD, NULL), -EINVAL);
}

/* ---- POSIX-06: blocking calls are safe points ------------------------------------- */

typedef struct { useconds_t delay; bool wake; osal_task_t owner; } stop_t;

/* What a stop request or a delivered signal does: marks the safe point and, for a
 * stop, wakes the waits the task is in. */
static void *request_stop(void *raw)
{
    const stop_t *st = raw;
    usleep(st->delay);
    g_signal = true;
    if (st->wake) duneos_vfs_wake_task(&g_v, st->owner);
    return NULL;
}

/* A task blocked with nothing to read leaves with EINTR when the stop request
 * wakes it, never waited inside lwIP, and a request that wakes nobody is seen at
 * the next slice. */
static void blocked_recv_ends_with(bool wake, unsigned max_ms)
{
    reset();
    int fd = mksock();
    char buf[4];
    stop_t st = { 30000, wake, osal_task_current() };
    pthread_t th;
    unsigned t0 = now_ms();
    pthread_create(&th, NULL, request_stop, &st);
    CHECK_INT(duneos_sock_recv(fd, buf, sizeof(buf), 0), -1);
    CHECK_INT(errno, EINTR);
    CHECK(now_ms() - t0 < max_ms);
    pthread_join(th, NULL);
    CHECK_INT(in_lwip_waits, 0);
    CHECK_INT(duneos_vfs_wait_active(&g_v.waits), 0);
    CHECK_INT(duneos_vfs_close(&g_v, fd), 0);
}

static void test_a_stop_ends_a_blocked_recv(void)
{
    blocked_recv_ends_with(true, DUNEOS_STOP_SLICE_MS);   /* woken: before the first slice ends */
    blocked_recv_ends_with(false, 30 + 2 * DUNEOS_STOP_SLICE_MS);
}

static void test_a_stop_ends_a_blocked_accept(void)
{
    reset();
    int fd = mksock();
    stop_t st = { 30000, true, osal_task_current() };
    pthread_t th;
    pthread_create(&th, NULL, request_stop, &st);
    CHECK_INT(duneos_sock_accept(fd, NULL, NULL), -1);
    CHECK_INT(errno, EINTR);
    pthread_join(th, NULL);
    CHECK_INT(in_lwip_waits, 0);
    CHECK_INT(duneos_vfs_wait_active(&g_v.waits), 0);
}

static volatile int g_sections_while_waiting = -1;

static void *peek_then_stop(void *raw)
{
    const stop_t *st = raw;
    usleep(st->delay);
    g_sections_while_waiting = (int)g_sections;
    g_signal = true;
    if (st->wake) duneos_vfs_wake_task(&g_v, st->owner);
    return NULL;
}

/* The wait for a connection is no kernel section: one held across a wait the app may
 * never end (a peer that never connects, a SIGTERM it ignores) cannot be stopped. */
static void test_a_blocked_accept_waits_outside_a_section(void)
{
    reset();
    int fd = mksock();
    g_sections_while_waiting = -1;
    stop_t st = { 40000, true, osal_task_current() };
    pthread_t th;
    pthread_create(&th, NULL, peek_then_stop, &st);
    CHECK_INT(duneos_sock_accept_adopt(fd, NULL, NULL, NULL), -1);
    CHECK_INT(errno, EINTR);
    pthread_join(th, NULL);
    CHECK_INT(g_sections_while_waiting, 0);
    CHECK_INT(g_sections, 0);
}

static int g_adopted_fd = -1;
static int g_sections_at_adopt = -1;

static void note_adopted(int fd)
{
    g_adopted_fd = fd;
    g_sections_at_adopt = (int)g_sections;
}

/* What the caller records about the new fd runs inside the section of the accept, so a
 * stop cannot fall between the adoption and the record. */
static void test_the_accepted_fd_is_recorded_inside_the_section(void)
{
    reset();
    int l = mksock();
    fs[0].pending = 1;
    g_adopted_fd = -1;
    g_sections_at_adopt = -1;
    int c = duneos_sock_accept_adopt(l, NULL, NULL, note_adopted);
    CHECK(c >= 0);
    CHECK_INT(g_adopted_fd, c);
    CHECK(g_sections_at_adopt >= 1);
    CHECK_INT(g_sections, 0);
    CHECK_INT(duneos_vfs_close(&g_v, c), 0);
    CHECK_INT(duneos_vfs_close(&g_v, l), 0);
}

typedef struct { int fd; int rc; int err; } accepter_t;

static void *accepter(void *arg)
{
    accepter_t *a = arg;
    a->rc = duneos_sock_accept_adopt(a->fd, NULL, NULL, NULL);
    a->err = errno;
    return NULL;
}

/* Two threads on one listener with one connection queued: one takes it, the other is told
 * it would block, and neither calls lwip_accept on an empty queue (which waits inside the
 * section) nor overlaps the other in it. */
static void test_two_accepters_never_wait_inside_lwip_for_the_connection_the_other_took(void)
{
    reset();
    int l = mksock();
    fs[0].pending = 1;
    fs[0].conn.nonblocking = true;
    accept_delay_us = 20000;
    accept_inside = accept_inside_max = 0;
    in_lwip_waits = 0;
    accepter_t a = { l, 0, 0 }, b = { l, 0, 0 };
    pthread_t ta, tb;
    pthread_create(&ta, NULL, accepter, &a);
    pthread_create(&tb, NULL, accepter, &b);
    pthread_join(ta, NULL);
    pthread_join(tb, NULL);
    accept_delay_us = 0;
    CHECK((a.rc >= 0) != (b.rc >= 0));
    accepter_t *loser = a.rc >= 0 ? &b : &a;
    CHECK_INT(loser->rc, -1);
    CHECK_INT(loser->err, EAGAIN);
    CHECK_INT(in_lwip_waits, 0);
    CHECK_INT(accept_inside_max, 1);
    CHECK_INT(g_sections, 0);
    duneos_vfs_close(&g_v, a.rc >= 0 ? a.rc : b.rc);
    CHECK_INT(duneos_vfs_close(&g_v, l), 0);

    /* a blocking listener with a connection for each: no overlap, no accept on an empty queue */
    reset();
    l = mksock();
    fs[0].pending = 2;
    accept_delay_us = 20000;
    accept_inside = accept_inside_max = 0;
    in_lwip_waits = 0;
    a = (accepter_t){ l, 0, 0 };
    b = (accepter_t){ l, 0, 0 };
    pthread_create(&ta, NULL, accepter, &a);
    pthread_create(&tb, NULL, accepter, &b);
    pthread_join(ta, NULL);
    pthread_join(tb, NULL);
    accept_delay_us = 0;
    CHECK(a.rc >= 0 && b.rc >= 0 && a.rc != b.rc);
    CHECK_INT(in_lwip_waits, 0);
    CHECK_INT(accept_inside_max, 1);
    duneos_vfs_close(&g_v, a.rc);
    duneos_vfs_close(&g_v, b.rc);
    CHECK_INT(duneos_vfs_close(&g_v, l), 0);
}

/* The app's addr and addrlen are written after the claim is gone, from a local copy, and a
 * short buffer is truncated with the real length reported. */
static void test_accept_writes_the_apps_address_after_the_claim_and_truncates(void)
{
    reset();
    int l = mksock();
    fs[0].pending = 2;
    fs[0].conn.nonblocking = true;
    unsigned char app[sizeof(struct sockaddr_in) + 4];
    memset(app, 0xEE, sizeof(app));
    socklen_t alen = 4;
    accept_addr_seen = NULL;
    int fd = duneos_sock_accept_adopt(l, (struct sockaddr *)app, &alen, NULL);
    CHECK(fd >= 0);
    CHECK(accept_addr_seen != NULL);
    CHECK(accept_addr_seen != (const void *)app);   /* lwIP never saw the app's pointer */
    CHECK_INT(alen, sizeof(struct sockaddr_in));    /* the real length */
    CHECK_INT(app[4], 0xEE);                        /* only 4 bytes were written */
    CHECK(app[0] != 0xEE || app[1] != 0xEE);
    duneos_vfs_close(&g_v, fd);

    alen = sizeof(struct sockaddr_in);
    fd = duneos_sock_accept_adopt(l, (struct sockaddr *)app, &alen, NULL);
    CHECK(fd >= 0);
    struct sockaddr_in got;
    memcpy(&got, app, sizeof(got));
    CHECK_INT(got.sin_family, AF_INET);
    CHECK_INT(got.sin_port, htons(7));
    CHECK_INT(alen, sizeof(struct sockaddr_in));
    duneos_vfs_close(&g_v, fd);
    CHECK_INT(duneos_vfs_close(&g_v, l), 0);
}

static void test_a_stop_ends_a_blocked_connect(void)
{
    reset();
    int fd = mksock();
    fs[0].slow_connect = true;
    stop_t st = { 30000, true, osal_task_current() };
    pthread_t th;
    pthread_create(&th, NULL, request_stop, &st);
    CHECK_INT(duneos_sock_connect(fd, (struct sockaddr *)&any_addr, sizeof(any_addr)), -1);
    CHECK_INT(errno, EINTR);
    pthread_join(th, NULL);
    CHECK_INT(in_lwip_waits, 0);
    CHECK(!fs[0].conn.nonblocking);                     /* the socket is handed back as it was */
}

static void test_a_stop_ends_a_blocked_send(void)
{
    reset();
    int fd = mksock();
    fs[0].sndspace = 0;
    stop_t st = { 30000, true, osal_task_current() };
    pthread_t th;
    pthread_create(&th, NULL, request_stop, &st);
    CHECK_INT(duneos_sock_send(fd, "abcd", 4, 0), -1);
    CHECK_INT(errno, EINTR);
    pthread_join(th, NULL);
    CHECK_INT(in_lwip_waits, 0);
}

static void test_a_safe_point_is_taken_before_a_wait_not_after_data(void)
{
    reset();
    int fd = mksock();
    char buf[4];
    g_signal = true;                            /* pending, but data is there */
    fire(SOCKET_OFFSET, NETCONN_EVT_RCVPLUS);
    CHECK_INT(duneos_sock_recv(fd, buf, sizeof(buf), 0), 3);
    g_signal = false;
}

/* What a blocked call is waiting for ends it. */
static void test_data_wakes_a_blocked_recv_and_a_connect_completes(void)
{
    reset();
    int fd = mksock();
    char buf[4];
    event_t ev = { SOCKET_OFFSET, NETCONN_EVT_RCVPLUS, 30000 };
    pthread_t th;
    pthread_create(&th, NULL, fire_later, &ev);
    CHECK_INT(duneos_sock_recv(fd, buf, sizeof(buf), 0), 3);
    pthread_join(th, NULL);
    CHECK_INT(in_lwip_waits, 0);

    int c = mksock();
    fs[1].slow_connect = true;
    event_t up = { SOCKET_OFFSET + 1, NETCONN_EVT_SENDPLUS, 30000 };
    pthread_create(&th, NULL, fire_later, &up);
    CHECK_INT(duneos_sock_connect(c, (struct sockaddr *)&any_addr, sizeof(any_addr)), 0);
    pthread_join(th, NULL);
    CHECK_INT(in_lwip_waits, 0);

    int f = mksock();
    fs[2].slow_connect = true;
    fs[2].so_error = ECONNREFUSED;
    event_t bad = { SOCKET_OFFSET + 2, NETCONN_EVT_SENDPLUS, 30000 };
    pthread_create(&th, NULL, fire_later, &bad);
    CHECK_INT(duneos_sock_connect(f, (struct sockaddr *)&any_addr, sizeof(any_addr)), -1);
    CHECK_INT(errno, ECONNREFUSED);
    pthread_join(th, NULL);
}

static int so_error_of(int fd)
{
    int e = -1;
    socklen_t len = sizeof(e);
    CHECK_INT(duneos_sock_getsockopt(fd, SOL_SOCKET, SO_ERROR, &e, &len), 0);
    return e;
}

static void test_a_reset_during_a_blocking_connect_is_a_refusal(void)
{
    reset();
    int f = mksock();
    fs[0].slow_connect = true;
    fs[0].so_error = ECONNRESET;
    event_t bad = { SOCKET_OFFSET, NETCONN_EVT_SENDPLUS, 30000 };
    pthread_t th;
    pthread_create(&th, NULL, fire_later, &bad);
    CHECK_INT(duneos_sock_connect(f, (struct sockaddr *)&any_addr, sizeof(any_addr)), -1);
    CHECK_INT(errno, ECONNREFUSED);
    pthread_join(th, NULL);
    CHECK_INT(in_lwip_waits, 0);
}

static void test_a_reset_during_a_nonblocking_connect_reads_as_refused_in_so_error(void)
{
    reset();
    int f = mksock();
    fs[0].conn.nonblocking = true;
    fs[0].slow_connect = true;
    CHECK_INT(duneos_sock_connect(f, (struct sockaddr *)&any_addr, sizeof(any_addr)), -1);
    CHECK_INT(errno, EINPROGRESS);
    CHECK_INT(so_error_of(f), 0);
    fs[0].so_error = ECONNRESET;
    CHECK_INT(so_error_of(f), ECONNREFUSED);
    CHECK_INT(so_error_of(f), 0);
}

/* lwIP answers getpeername from SYN_SENT on: only the writable state tells that the
 * handshake is over, so a SO_ERROR of 0 read before it must keep the slot. */
static void test_a_so_error_of_zero_during_the_handshake_keeps_the_refusal(void)
{
    reset();
    int f = mksock();
    fs[0].conn.nonblocking = true;
    fs[0].slow_connect = true;
    CHECK_INT(duneos_sock_connect(f, (struct sockaddr *)&any_addr, sizeof(any_addr)), -1);
    struct sockaddr_in peer;
    socklen_t plen = sizeof(peer);
    CHECK_INT(duneos_sock_getpeername(f, (struct sockaddr *)&peer, &plen), 0);
    CHECK_INT(so_error_of(f), 0);
    CHECK_INT(so_error_of(f), 0);
    fs[0].so_error = ECONNRESET;
    CHECK_INT(so_error_of(f), ECONNREFUSED);
}

static int start_connect(int *idx);

static void test_a_second_connect_or_a_transfer_after_a_refusal_is_refused_too(void)
{
    reset();
    int i;
    int a = start_connect(&i);
    fs[i].connect_err = ECONNRESET;
    CHECK_INT(duneos_sock_connect(a, (struct sockaddr *)&any_addr, sizeof(any_addr)), -1);
    CHECK_INT(errno, ECONNREFUSED);
    CHECK_INT(duneos_sock_connect(a, (struct sockaddr *)&any_addr, sizeof(any_addr)), -1);
    CHECK_INT(errno, ECONNRESET);

    int r = start_connect(&i);
    fs[i].io_err = ECONNRESET;
    char buf[4];
    CHECK_INT(duneos_sock_recv(r, buf, sizeof(buf), 0), -1);
    CHECK_INT(errno, ECONNREFUSED);
    CHECK_INT(duneos_sock_recv(r, buf, sizeof(buf), 0), -1);
    CHECK_INT(errno, ECONNRESET);

    int s = start_connect(&i);
    fs[i].io_err = ECONNRESET;
    CHECK_INT(duneos_sock_send(s, "x", 1, 0), -1);
    CHECK_INT(errno, ECONNREFUSED);
    CHECK_INT(duneos_sock_send(s, "x", 1, 0), -1);
    CHECK_INT(errno, ECONNRESET);
}

static void test_a_reset_of_an_established_connection_stays_a_reset(void)
{
    reset();
    int a = mksock();
    CHECK_INT(duneos_sock_connect(a, (struct sockaddr *)&any_addr, sizeof(any_addr)), 0);
    fs[0].so_error = ECONNRESET;
    CHECK_INT(so_error_of(a), ECONNRESET);

    int b = mksock();
    fs[1].conn.nonblocking = true;
    fs[1].slow_connect = true;
    CHECK_INT(duneos_sock_connect(b, (struct sockaddr *)&any_addr, sizeof(any_addr)), -1);
    CHECK_INT(errno, EINPROGRESS);
    fs[1].snd = true;                        /* the handshake finished: writable, no error */
    CHECK_INT(so_error_of(b), 0);
    fs[1].so_error = ECONNRESET;
    CHECK_INT(so_error_of(b), ECONNRESET);
}

/* A non-blocking connect left in progress on the next free fake socket; returns the
 * fd and its fake index. */
static int start_connect(int *idx)
{
    int i = 0;
    while (fs[i].used) i++;
    int fd = mksock();
    fs[i].conn.nonblocking = true;
    fs[i].slow_connect = true;
    CHECK_INT(duneos_sock_connect(fd, (struct sockaddr *)&any_addr, sizeof(any_addr)), -1);
    CHECK_INT(errno, EINPROGRESS);
    if (idx) *idx = i;
    return fd;
}

static void test_a_closed_connect_in_progress_leaves_its_handle_clean(void)
{
    reset();
    int i;
    int a = start_connect(&i);
    CHECK_INT(duneos_vfs_close(&g_v, a), 0);
    int b = mksock();                           /* lwIP hands the same handle back */
    CHECK_INT(duneos_sock_connect(b, (struct sockaddr *)&any_addr, sizeof(any_addr)), 0);
    fs[i].so_error = ECONNRESET;
    CHECK_INT(so_error_of(b), ECONNRESET);
}

static void test_a_reset_after_the_connection_was_used_reads_as_a_reset(void)
{
    reset();
    int i;
    int a = start_connect(&i);
    char buf[4];                                /* nobody asked SO_ERROR */
    fs[i].rcv = true;
    CHECK(duneos_sock_recv(a, buf, sizeof(buf), MSG_DONTWAIT) > 0);
    fs[i].so_error = ECONNRESET;
    CHECK_INT(so_error_of(a), ECONNRESET);

    int c = start_connect(&i);
    CHECK_INT(duneos_sock_send(c, "x", 1, 0), 1);
    fs[i].so_error = ECONNRESET;
    CHECK_INT(so_error_of(c), ECONNRESET);
}

static void test_a_full_connect_table_keeps_lwips_reset_for_the_overflow(void)
{
    reset();
    int fds[16];
    for (int k = 0; k < 16; k++) fds[k] = start_connect(NULL);
    int i;
    int over = start_connect(&i);               /* the 17th: not tracked */
    fs[i].so_error = ECONNRESET;
    CHECK_INT(so_error_of(over), ECONNRESET);

    fs[0].so_error = ECONNRESET;                /* a tracked one still reads refused */
    CHECK_INT(so_error_of(fds[0]), ECONNREFUSED);

    CHECK_INT(duneos_vfs_close(&g_v, fds[1]), 0);   /* a closed slot is free again */
    int j;
    int again = start_connect(&j);
    fs[j].so_error = ECONNRESET;
    CHECK_INT(so_error_of(again), ECONNREFUSED);
}

static void *add_room_later(void *unused)
{
    (void)unused;
    usleep(30000);
    fs[0].sndspace = 3;
    fire(SOCKET_OFFSET, NETCONN_EVT_SENDPLUS);
    return NULL;
}

static void test_a_send_goes_on_until_it_all_moved(void)
{
    reset();
    int fd = mksock();
    fs[0].sndspace = 2;                          /* two now, three when lwIP frees room */
    pthread_t th;
    pthread_create(&th, NULL, add_room_later, NULL);
    CHECK_INT(duneos_sock_send(fd, "abcde", 5, 0), 5);
    pthread_join(th, NULL);
    CHECK_INT(fs[0].sent, 5);
    CHECK_INT(in_lwip_waits, 0);
}

static volatile int trickle_gave_up;

/* Each piece is freed only once the sender consumed the previous one; a sender that never does
 * is released with no limit after two seconds, and the test reports it. */
static void *trickle_room(void *unused)
{
    (void)unused;
    for (int i = 0; i < 6; i++) {
        int waited = 0;
        while (*(volatile long *)&fs[0].sndspace != 0 && waited < 1000) {
            usleep(2000);
            waited++;
        }
        if (waited >= 1000) {
            trickle_gave_up = 1;
            fs[0].sndspace = -1;
            fire(SOCKET_OFFSET, NETCONN_EVT_SENDPLUS);
            return NULL;
        }
        usleep(10000);
        fs[0].sndspace = 3;
        fire(SOCKET_OFFSET, NETCONN_EVT_SENDPLUS);
    }
    return NULL;
}

/* lwIP now calls a socket writable with one byte free, so room arrives in pieces smaller
 * than what is left to send. */
static void test_a_blocking_send_survives_room_freed_in_small_pieces(void)
{
    reset();
    int fd = mksock();
    fs[0].sndspace = 0;
    trickle_gave_up = 0;
    pthread_t th;
    pthread_create(&th, NULL, trickle_room, NULL);
    unsigned long before = heap_calls;
    CHECK_INT(duneos_sock_send(fd, "abcdefghijklmnopqr", 18, 0), 18);
    CHECK_INT(heap_calls - before, 0);
    pthread_join(th, NULL);
    CHECK_INT(trickle_gave_up, 0);
    CHECK_INT(fs[0].sent, 18);
    CHECK_INT(in_lwip_waits, 0);
}

static void test_the_sockets_timeout_and_the_nonblocking_flags_are_kept(void)
{
    reset();
    int fd = mksock();
    char buf[4];
    fs[0].rcvtimeo_ms = 100;
    unsigned t0 = now_ms();
    CHECK_INT(duneos_sock_recv(fd, buf, sizeof(buf), 0), -1);
    CHECK_INT(errno, EAGAIN);
    CHECK(now_ms() - t0 >= 100);
    CHECK(now_ms() - t0 < 100 + 3 * DUNEOS_STOP_SLICE_MS);

    fs[0].rcvtimeo_ms = 0;
    CHECK_INT(duneos_sock_recv(fd, buf, sizeof(buf), MSG_DONTWAIT), -1);
    CHECK_INT(errno, EAGAIN);
    fs[0].conn.nonblocking = true;
    CHECK_INT(duneos_sock_recv(fd, buf, sizeof(buf), 0), -1);
    CHECK_INT(errno, EAGAIN);
    CHECK_INT(in_lwip_waits, 0);

    fs[0].eof = true;                           /* the peer closed: 0, not a wait */
    fs[0].conn.nonblocking = false;
    CHECK_INT(duneos_sock_recv(fd, buf, sizeof(buf), 0), 0);
}

/* ---- POSIX-06: socket() before the stack, getaddrinfo ----------------------------- */

static void test_socket_before_lwip_is_enetdown(void)
{
    reset();
    g_stack_up = false;
    CHECK_INT(duneos_sock_socket(AF_INET, SOCK_STREAM, 0), -1);
    CHECK_INT(errno, ENETDOWN);
    CHECK_INT(lwip_socket_calls, 0);
    struct addrinfo *res = (struct addrinfo *)1;
    CHECK_INT(duneos_sock_getaddrinfo("x", "80", NULL, &res), EAI_FAIL);
    CHECK_INT(lwip_gai_calls, 0);
    g_stack_up = true;
    CHECK(duneos_sock_socket(AF_INET, SOCK_STREAM, 0) >= 0);
}

static void test_addrinfo_lists_are_reclaimed_at_reap(void)
{
    reset();
    ai_live = 0;
    struct addrinfo *a, *b;
    CHECK_INT(duneos_sock_getaddrinfo("x", "80", NULL, &a), 0);
    CHECK_INT(duneos_sock_getaddrinfo("y", "80", NULL, &b), 0);
    CHECK_INT(ai_live, 2);

    duneos_sock_freeaddrinfo(a);
    CHECK_INT(ai_live, 1);
    duneos_sock_freeaddrinfo(a);                 /* a second free of it is ignored */
    CHECK_INT(ai_live, 1);
    struct addrinfo stack_one = { 0 };
    duneos_sock_freeaddrinfo(&stack_one);        /* never handed out: ignored */
    duneos_sock_freeaddrinfo(NULL);
    CHECK_INT(ai_live, 1);

    int other;
    CHECK_INT(duneos_sock_task_reap(&other), 0);   /* another task's reap touches nothing */
    CHECK_INT(ai_live, 1);
    CHECK_INT(duneos_sock_task_reap(osal_task_current()), 1);
    CHECK_INT(ai_live, 0);
    CHECK_INT(duneos_sock_task_reap(osal_task_current()), 0);
}

static void test_a_full_addrinfo_table_fails_the_lookup(void)
{
    reset();
    ai_live = 0;
    struct addrinfo *l[16], *extra = NULL;
    for (int i = 0; i < 16; i++) CHECK_INT(duneos_sock_getaddrinfo("x", "80", NULL, &l[i]), 0);
    CHECK_INT(duneos_sock_getaddrinfo("x", "80", NULL, &extra), EAI_MEMORY);
    CHECK(extra == NULL);
    CHECK_INT(ai_live, 16);                      /* the one lwIP made was released */
    CHECK_INT(duneos_sock_task_reap(osal_task_current()), 16);
    CHECK_INT(ai_live, 0);
}


/* ---- STOP-FORCE-01: the lookup keeps its request in kernel memory ----------------------------- */

static double wall_ms(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (double)t.tv_sec * 1000.0 + (double)t.tv_nsec / 1e6;
}

typedef struct { useconds_t delay; int what; } dns_event_t;

static void *dns_event_thread(void *arg)
{
    dns_event_t *e = arg;
    usleep(e->delay);
    if (e->what == 0) g_stop_pending = true;
    else dns_answer_all(true);
    return NULL;
}

static void test_a_lookup_resolves_the_name_and_builds_the_result_from_the_answer(void)
{
    reset();
    ai_live = 0;
    struct addrinfo *res = NULL;
    CHECK_INT(duneos_sock_getaddrinfo("example.test", "80", NULL, &res), 0);
    CHECK(res != NULL);
    CHECK_INT(dns_calls, 1);
    CHECK_INT(lwip_gai_calls, 0);          /* lwIP is never asked again: no second query, ever */
    CHECK_INT(g_sections, 0);
    CHECK_INT(res->ai_family, AF_INET);
    struct sockaddr_in *in = (struct sockaddr_in *)res->ai_addr;
    CHECK_INT(in->sin_addr.s_addr, htonl(0x0a000001));
    CHECK_INT(in->sin_port, htons(80));
    CHECK(res->ai_next == NULL);
    CHECK(res->ai_canonname == NULL);
    duneos_sock_freeaddrinfo(res);
    CHECK_INT(ai_live, 0);
}

static void test_a_failed_lookup_fails_and_a_null_host_asks_no_resolver(void)
{
    reset();
    struct addrinfo *res = NULL;
    dns_mode = DNS_FAILS;
    CHECK_INT(duneos_sock_getaddrinfo("nowhere.test", "80", NULL, &res), EAI_FAIL);
    CHECK(res == NULL);
    CHECK_INT(lwip_gai_calls, 0);
    CHECK_INT(g_sections, 0);

    dns_calls = 0;
    CHECK_INT(duneos_sock_getaddrinfo(NULL, "80", NULL, &res), 0);
    CHECK_INT(dns_calls, 0);
    duneos_sock_freeaddrinfo(res);

    struct addrinfo hints = { .ai_flags = AI_NUMERICHOST };
    CHECK_INT(duneos_sock_getaddrinfo("10.1.2.3", "80", &hints, &res), 0);
    CHECK_INT(dns_calls, 0);
    duneos_sock_freeaddrinfo(res);
}

static void test_a_stop_ends_a_lookup_that_never_answers(void)
{
    reset();
    dns_mode = DNS_LATER;
    pthread_t th;
    dns_event_t e = { 30000, 0 };
    pthread_create(&th, NULL, dns_event_thread, &e);
    struct addrinfo *res = NULL;
    double t0 = wall_ms();
    CHECK_INT(duneos_sock_getaddrinfo("silent.test", "80", NULL, &res), EAI_AGAIN);
    double took = wall_ms() - t0;
    pthread_join(th, NULL);
    CHECK(took < 100.0);
    CHECK(res == NULL);
    CHECK_INT(g_sections, 0);
    dns_answer_all(true);
}

static void *lookup_in_a_thread(void *arg)
{
    char gone_stack[512];
    memset(gone_stack, 0x5a, sizeof(gone_stack));
    struct addrinfo *res = NULL;
    *(int *)arg = duneos_sock_getaddrinfo("silent.test", "80", NULL, &res);
    return gone_stack[0] == 0 ? gone_stack : NULL;
}

static void test_a_late_answer_touches_nothing_of_the_caller(void)
{
    reset();
    dns_mode = DNS_LATER;
    g_stop_pending = true;
    pthread_t th;
    int rc = 0;
    pthread_create(&th, NULL, lookup_in_a_thread, &rc);
    pthread_join(th, NULL);
    CHECK_INT(rc, EAI_AGAIN);
    CHECK_INT(dns_n_waiting, 1);
    /* the caller's thread, its stack and its frame are gone: the answer finds
     * only the kernel's request */
    dns_answer_all(true);
    CHECK_INT(dns_n_waiting, 0);
}

static void test_abandoned_lookups_return_every_byte_once_answered(void)
{
    reset();
    dns_mode = DNS_LATER;
    for (int i = 0; i < 20; i++) {
        g_stop_pending = true;
        struct addrinfo *res = NULL;
        CHECK_INT(duneos_sock_getaddrinfo("silent.test", "80", NULL, &res), EAI_AGAIN);
    }
    CHECK_INT(dns_n_waiting, 20);
    void *reqs[20];
    for (int i = 0; i < 20; i++) reqs[i] = dns_waiting[i].arg;
    dns_answer_all(true);
    CHECK_INT(dns_n_waiting, 0);
#ifdef __SANITIZE_ADDRESS__
    for (int i = 0; i < 20; i++) CHECK(__asan_address_is_poisoned(reqs[i]));
#else
    (void)reqs;
#endif
}

static void test_a_handled_signal_does_not_end_the_lookup(void)
{
    reset();
    dns_mode = DNS_LATER;
    g_leave_delivers = true;
    ai_live = 0;
    g_stop_pending = true;
    pthread_t th;
    dns_event_t e = { 150000, 1 };
    pthread_create(&th, NULL, dns_event_thread, &e);
    struct addrinfo *res = NULL;
    CHECK_INT(duneos_sock_getaddrinfo("slow.test", "80", NULL, &res), 0);
    pthread_join(th, NULL);
    CHECK(res != NULL);
    duneos_sock_freeaddrinfo(res);
    CHECK_INT(ai_live, 0);
    CHECK_INT(g_sections, 0);
}

static void hold_the_give(void)
{
    g_stop_pending = true;   /* the caller stops at its next slice */
    usleep(200000);
}

static void *answer_thread(void *unused)
{
    (void)unused;
    t_answering = true;
    dns_answer_all(true);
    t_answering = false;
    return NULL;
}

/* The answer has claimed the request and not yet signalled it when the caller stops:
 * the caller must not free the semaphore the answering side is about to give. */
static void test_an_abandon_between_the_claim_and_the_give_leaves_the_semaphore_alone(void)
{
    reset();
    dns_mode = DNS_LATER;
    g_n_destroyed = 0;
    g_give_after_destroy = false;
    g_in_give = false;
    g_before_give = hold_the_give;
    pthread_t lt, at;
    int rc = 0;
    pthread_create(&lt, NULL, lookup_in_a_thread, &rc);
    while (__atomic_load_n(&dns_n_waiting, __ATOMIC_ACQUIRE) < 1) usleep(1000);
    pthread_create(&at, NULL, answer_thread, NULL);
    pthread_join(at, NULL);
    pthread_join(lt, NULL);
    g_before_give = NULL;
    CHECK(g_in_give);
    CHECK_INT(rc, EAI_AGAIN);
    CHECK(!g_give_after_destroy);
}

static void *go_overdue(void *unused)
{
    (void)unused;
    usleep(120000);
    g_overdue = true;
    return NULL;
}

/* A signal the app handled or ignored does not end the lookup, but the grace of the stop
 * running out does: the app leaves the section before the liveness bound, and the
 * supervisor can then delete it. */
static void test_a_lookup_ends_when_the_grace_of_a_delivered_stop_is_over(void)
{
    reset();
    dns_mode = DNS_LATER;
    pthread_t th;
    pthread_create(&th, NULL, go_overdue, NULL);
    struct addrinfo *res = NULL;
    double t0 = wall_ms();
    CHECK_INT(duneos_sock_getaddrinfo("silent.test", "80", NULL, &res), EAI_AGAIN);
    double took = wall_ms() - t0;
    pthread_join(th, NULL);
    CHECK(took >= 100.0 && took < 400.0);
    CHECK(res == NULL);
    CHECK_INT(g_sections, 0);
    dns_answer_all(true);
}

/* A bad argument is reported before any query goes out. */
static void test_a_bad_argument_is_reported_before_a_query(void)
{
    reset();
    struct addrinfo *res = NULL;
    CHECK_INT(duneos_sock_getaddrinfo("example.test", "http", NULL, &res), EAI_SERVICE);
    CHECK_INT(duneos_sock_getaddrinfo("example.test", "70000", NULL, &res), EAI_SERVICE);
    struct addrinfo bad = { .ai_family = AF_UNIX };
    CHECK_INT(duneos_sock_getaddrinfo("example.test", "80", &bad, &res), EAI_FAMILY);
    CHECK_INT(duneos_sock_getaddrinfo(NULL, NULL, NULL, &res), EAI_NONAME);
    CHECK_INT(dns_calls, 0);
    CHECK_INT(lwip_gai_calls, 0);
    CHECK_INT(g_sections, 0);
}

/* The result is built from the addresses the resolver answered with, in lwIP's own shape:
 * every address in order, the canonical name on the first, V4-mapped when asked. */
static void test_the_result_carries_every_address_the_canonical_name_and_the_mapping(void)
{
    reset();
    ai_live = 0;
    dns_answer_count = 3;
    struct addrinfo hints = { .ai_flags = AI_CANONNAME, .ai_socktype = SOCK_STREAM, .ai_protocol = 6 };
    struct addrinfo *res = NULL;
    CHECK_INT(duneos_sock_getaddrinfo("example.test", "8080", &hints, &res), 0);
    CHECK_INT(dns_calls, 1);
    CHECK_INT(lwip_gai_calls, 0);
    int n = 0;
    for (struct addrinfo *a = res; a; a = a->ai_next, n++) {
        struct sockaddr_in *in = (struct sockaddr_in *)a->ai_addr;
        CHECK_INT(in->sin_addr.s_addr, htonl(0x0a000001 + n));
        CHECK_INT(in->sin_port, htons(8080));
        CHECK_INT(a->ai_socktype, SOCK_STREAM);
        CHECK_INT(a->ai_protocol, 6);
        CHECK_INT(a->ai_addrlen, sizeof(struct sockaddr_storage));
        if (n == 0) CHECK_STR(a->ai_canonname, "example.test");
        else CHECK(a->ai_canonname == NULL);
    }
    CHECK_INT(n, 3);
    CHECK_INT(ai_live, 3);
    duneos_sock_freeaddrinfo(res);
    CHECK_INT(ai_live, 0);

    dns_answer_count = 1;
    hints = (struct addrinfo){ .ai_family = AF_INET6, .ai_flags = AI_V4MAPPED };
    CHECK_INT(duneos_sock_getaddrinfo("example.test", "80", &hints, &res), 0);
    CHECK_INT(dns_last_type, LWIP_DNS_ADDRTYPE_IPV6_IPV4);
    CHECK_INT(res->ai_family, AF_INET6);
    struct sockaddr_in6 *in6 = (struct sockaddr_in6 *)res->ai_addr;
    CHECK_INT(((uint32_t *)&in6->sin6_addr)[2], htonl(0x0000ffff));
    CHECK_INT(((uint32_t *)&in6->sin6_addr)[3], htonl(0x0a000001));
    duneos_sock_freeaddrinfo(res);

    hints.ai_flags = 0;
    CHECK_INT(duneos_sock_getaddrinfo("example.test", "80", &hints, &res), 0);
    CHECK_INT(dns_last_type, LWIP_DNS_ADDRTYPE_IPV6);
    duneos_sock_freeaddrinfo(res);
    CHECK_INT(ai_live, 0);
}

/* A numeric host, or no host, never asks the resolver: lwIP builds it from the original
 * arguments. */
static void test_a_numeric_or_missing_host_goes_to_lwip_with_the_original_arguments(void)
{
    reset();
    ai_live = 0;
    struct addrinfo hints = { .ai_flags = AI_NUMERICHOST | AI_CANONNAME, .ai_family = AF_INET };
    struct addrinfo *res = NULL;
    CHECK_INT(duneos_sock_getaddrinfo("10.1.2.3", "80", &hints, &res), 0);
    CHECK_STR(gai_node, "10.1.2.3");
    CHECK_INT(gai_hint_flags, AI_NUMERICHOST | AI_CANONNAME);
    CHECK_INT(gai_hint_family, AF_INET);
    CHECK_INT(dns_calls, 0);
    duneos_sock_freeaddrinfo(res);
    CHECK_INT(ai_live, 0);
}

/* A name of 255 characters is resolved, one of 256 is refused without a query. */
static void test_a_name_up_to_255_characters_is_resolved(void)
{
    reset();
    ai_live = 0;
    char name[300];
    memset(name, 'a', sizeof(name));
    name[255] = '\0';
    struct addrinfo *res = NULL;
    struct addrinfo hints = { .ai_flags = AI_CANONNAME };
    CHECK_INT(duneos_sock_getaddrinfo(name, "80", &hints, &res), 0);
    CHECK_INT(dns_last_len, 255);
    CHECK_INT((int)strlen(res->ai_canonname), 255);
    duneos_sock_freeaddrinfo(res);

    dns_calls = 0;
    name[255] = 'a';
    name[256] = '\0';
    CHECK_INT(duneos_sock_getaddrinfo(name, "80", NULL, &res), EAI_FAIL);
    CHECK_INT(dns_calls, 0);
    CHECK_INT(ai_live, 0);
}

/* ---- the raw ICMP path ping reads -------------------------------------------------------------- */

#define ICMP_REPLY_LEN (20 + 8 + 56)

static void stage_echo_reply(fsock_t *s, uint16_t id, uint16_t seq, uint32_t src)
{
    memset(s->rx, 0, sizeof(s->rx));
    s->rx[0] = 0x45;
    s->rx[8] = 63;
    s->rx[9] = 1;
    memcpy(s->rx + 12, &src, 4);
    uint8_t *icmp = s->rx + 20;
    icmp[0] = 0;
    icmp[4] = (uint8_t)(id >> 8);
    icmp[5] = (uint8_t)id;
    icmp[6] = (uint8_t)(seq >> 8);
    icmp[7] = (uint8_t)seq;
    memset(icmp + 8, 0x42, 56);
    s->rx_len = ICMP_REPLY_LEN;
    s->rx_has_from = true;
    memset(&s->rx_from, 0, sizeof(s->rx_from));
    s->rx_from.sin_family = AF_INET;
    s->rx_from.sin_addr.s_addr = src;
}

static void test_a_raw_icmp_reply_wakes_select_and_recvfrom_keeps_the_ip_header(void)
{
    reset();
    int fd = duneos_sock_socket(AF_INET, SOCK_RAW, IPPROTO_ICMP);
    CHECK(fd >= 0);
    fsock_t *s = sock_of(SOCKET_OFFSET);
    CHECK(s != NULL);
    CHECK_INT(s->type, SOCK_RAW);

    const uint32_t gw = 0x0101a8c0u;   /* 192.168.1.1, first octet in the low byte */
    struct sockaddr_in dst = { .sin_family = AF_INET };
    dst.sin_addr.s_addr = gw;
    uint8_t request[64] = { 8 };
    CHECK_INT(duneos_sock_sendto(fd, request, sizeof(request), 0, (struct sockaddr *)&dst,
                                 sizeof(dst)), 64);
    CHECK_INT(s->sent, 64);

    /* No reply: select() gives up, and only once the whole second has passed. */
    const struct timeval one = { 1, 0 };
    unsigned t0 = now_ms();
    CHECK_INT(sel(fd, true, false, false, &one), 0);
    CHECK(now_ms() - t0 >= 990);

    /* The reply arrives while select() waits: it wakes well before the timeout. */
    stage_echo_reply(s, 0xD0E5, 2, gw);
    event_t ev = { SOCKET_OFFSET, NETCONN_EVT_RCVPLUS, 100000 };
    pthread_t th;
    pthread_create(&th, NULL, fire_later, &ev);
    t0 = now_ms();
    CHECK_INT(sel(fd, true, false, false, &one), 1);
    CHECK(now_ms() - t0 < 900);
    pthread_join(th, NULL);

    uint8_t buf[128];
    struct sockaddr_in from;
    socklen_t fromlen = sizeof(from);
    memset(&from, 0, sizeof(from));
    CHECK_INT(duneos_sock_recvfrom(fd, buf, sizeof(buf), 0, (struct sockaddr *)&from, &fromlen),
              ICMP_REPLY_LEN);
    CHECK_INT(buf[0], 0x45);
    CHECK_INT(buf[9], 1);
    CHECK_INT(buf[20], 0);
    CHECK_INT((buf[24] << 8) | buf[25], 0xD0E5);
    CHECK_INT((buf[26] << 8) | buf[27], 2);
    CHECK_INT(from.sin_family, AF_INET);
    CHECK_INT(from.sin_addr.s_addr, gw);
    CHECK_INT(in_lwip_waits, 0);

    /* A reply already queued is readable at once. */
    stage_echo_reply(s, 0xD0E5, 3, gw);
    fire(SOCKET_OFFSET, NETCONN_EVT_RCVPLUS);
    const struct timeval zero = { 0, 0 };
    CHECK_INT(sel(fd, true, false, false, &zero), 1);
}

/* ---- the interface layer through a socket fd (NET-CORE-01) ----------------------------------- */

#define IP4(a, b, c, d) ((uint32_t)(a) | (uint32_t)(b) << 8 | (uint32_t)(c) << 16 | (uint32_t)(d) << 24)
#define MASK24 IP4(255, 255, 255, 0)

static int nd_tx(void *ctx, const uint8_t *f, size_t n)
{
    (void)ctx; (void)f; (void)n;
    return 0;
}

static int H_wlan, H_ap, H_eth;

static void netdev_fixture(void)
{
    static bool done;
    if (!done) {
        done = true;
        static struct netif loopif = {
            .ip_addr = { 0x0100007f }, .netmask = { 0x000000ff }, .mtu = 65535, .name = { 'l', 'o' },
        };
        lwip_sim.loopif = &loopif;
        CHECK_INT(netdev_stack_start(), 0);
        netdev_desc_t w = { .name = "wlan0", .type = NETDEV_WIFI_STA, .mtu = 1500, .metric = 600,
                            .method = NETDEV_ADDR_NONE, .tx = nd_tx, .mac = { 2, 0, 0, 0, 0, 1 } };
        netdev_desc_t a = { .name = "ap0", .type = NETDEV_WIFI_AP, .mtu = 1500, .metric = 700,
                            .flags = NETDEV_F_TRANSIENT, .tx = nd_tx, .mac = { 2, 0, 0, 0, 0, 2 } };
        netdev_desc_t e = { .name = "eth0", .type = NETDEV_ETHERNET, .mtu = 1500, .metric = 100,
                            .tx = nd_tx, .mac = { 2, 0, 0, 0, 0, 3 } };
        H_wlan = netdev_register(&w);
        H_ap   = netdev_register(&a);
        H_eth  = netdev_register(&e);
        CHECK(H_wlan >= 0 && H_ap >= 0 && H_eth >= 0);
    }
    const int hs[3] = { H_wlan, H_ap, H_eth };
    for (int i = 0; i < 3; i++) {
        netdev_dhcps_stop(hs[i]);
        netdev_set_carrier(hs[i], false);
        netdev_set_method(hs[i], NETDEV_ADDR_NONE);
    }
    netdev_set_metric(H_eth, 100);
    g_perms = ~0u;
}

static struct duneos_ifreq named(const char *name)
{
    struct duneos_ifreq r;
    memset(&r, 0, sizeof(r));
    snprintf(r.ifr_name, sizeof(r.ifr_name), "%s", name);
    return r;
}

static int sioc(int fd, int cmd, struct duneos_ifreq *r)
{
    return duneos_vfs_ioctl(&g_v, fd, cmd, r);
}

static void test_interface_ioctls_through_a_socket_fd(void)
{
    reset();
    netdev_fixture();
    int fd = mksock();

    CHECK_INT(netdev_set_addr(H_eth, IP4(10, 0, 0, 2), MASK24), 0);
    CHECK_INT(netdev_set_gateway(H_eth, IP4(10, 0, 0, 1)), 0);
    CHECK_INT(netdev_set_carrier(H_eth, true), 0);

    struct duneos_ifreq r = named("eth0");
    CHECK_INT(sioc(fd, DUNEOS_SIOCGIFFLAGS, &r), 0);
    CHECK_INT(r.u.flags & (DUNEOS_IFF_UP | DUNEOS_IFF_RUNNING | DUNEOS_IFF_BROADCAST | DUNEOS_IFF_MULTICAST),
              DUNEOS_IFF_UP | DUNEOS_IFF_RUNNING | DUNEOS_IFF_BROADCAST | DUNEOS_IFF_MULTICAST);
    r = named("ap0");
    CHECK_INT(sioc(fd, DUNEOS_SIOCGIFFLAGS, &r), 0);
    CHECK_INT(r.u.flags & (DUNEOS_IFF_UP | DUNEOS_IFF_RUNNING), 0);

    r = named("eth0");
    CHECK_INT(sioc(fd, DUNEOS_SIOCGIFHWADDR, &r), 0);
    CHECK_INT(r.u.hw.family, DUNEOS_ARPHRD_ETHER);
    CHECK_INT(r.u.hw.data[0], 2);
    CHECK_INT(r.u.hw.data[5], 3);
    r = named("eth0");
    CHECK_INT(sioc(fd, DUNEOS_SIOCGIFADDR, &r), 0);
    CHECK_INT(r.u.in.sin_family, 2);
    CHECK_INT(r.u.in.sin_addr, IP4(10, 0, 0, 2));
    r = named("eth0");
    CHECK_INT(sioc(fd, DUNEOS_SIOCGIFNETMASK, &r), 0);
    CHECK_INT(r.u.in.sin_addr, MASK24);
    r = named("eth0");
    CHECK_INT(sioc(fd, DUNEOS_SIOCGIFMTU, &r), 0);
    CHECK_INT(r.u.ivalue, 1500);
    r = named("eth0");
    CHECK_INT(sioc(fd, DUNEOS_SIOCGIFINDEX, &r), 0);
    CHECK_INT(r.u.ivalue, H_eth + 1);
    r = named("eth0");
    CHECK_INT(sioc(fd, DUNEOS_SIOCGIFMETRIC, &r), 0);
    CHECK_INT(r.u.ivalue, 100);
    r = named("eth0");
    CHECK_INT(sioc(fd, DUNEOS_SIOCGIFMETHOD, &r), 0);
    CHECK_INT(r.u.ivalue, DUNEOS_IF_METHOD_STATIC);
    r = named("ap0");
    CHECK_INT(sioc(fd, DUNEOS_SIOCGIFADDR, &r), -EADDRNOTAVAIL);

    /* Each write changes the registry. */
    r = named("eth0");
    r.u.in.sin_family = 2;
    r.u.in.sin_addr   = IP4(10, 0, 9, 2);
    CHECK_INT(sioc(fd, DUNEOS_SIOCSIFADDR, &r), 0);
    netdev_info_t in;
    CHECK_INT(netdev_info(H_eth, &in), 0);
    CHECK_INT(in.ip, IP4(10, 0, 9, 2));
    CHECK_INT(in.mask, MASK24);
    r = named("eth0");
    r.u.in.sin_family = 2;
    r.u.in.sin_addr   = IP4(255, 255, 0, 0);
    CHECK_INT(sioc(fd, DUNEOS_SIOCSIFNETMASK, &r), 0);
    CHECK_INT(netdev_info(H_eth, &in), 0);
    CHECK_INT(in.mask, IP4(255, 255, 0, 0));
    r = named("eth0");
    r.u.ivalue = 250;
    CHECK_INT(sioc(fd, DUNEOS_SIOCSIFMETRIC, &r), 0);
    CHECK_INT(netdev_info(H_eth, &in), 0);
    CHECK_INT(in.metric, 250);
    r = named("eth0");
    r.u.ivalue = -1;
    CHECK_INT(sioc(fd, DUNEOS_SIOCSIFMETRIC, &r), -EINVAL);

    r = named("eth0");
    r.u.flags = 0;
    CHECK_INT(sioc(fd, DUNEOS_SIOCSIFFLAGS, &r), -EOPNOTSUPP);

    r = named("eth0");
    r.u.in.sin_family = 2;
    r.u.in.sin_addr   = IP4(10, 0, 0, 1);
    CHECK_INT(sioc(fd, DUNEOS_SIOCSIFADDR, &r), 0);
    r = named("eth0");
    r.u.dhcps.first = IP4(10, 0, 0, 20);
    r.u.dhcps.last  = IP4(10, 0, 0, 30);
    r.u.dhcps.flags = DUNEOS_DHCPS_ROUTER;
    CHECK_INT(sioc(fd, DUNEOS_SIOCSDHCPSTART, &r), 0);
    CHECK_INT(netdev_info(H_eth, &in), 0);
    CHECK(in.dhcps);
    CHECK_INT(sioc(fd, DUNEOS_SIOCSDHCPSTART, &r), -EBUSY);
    r = named("eth0");
    CHECK_INT(sioc(fd, DUNEOS_SIOCSDHCPSTOP, &r), 0);
    CHECK_INT(netdev_info(H_eth, &in), 0);
    CHECK(!in.dhcps);

    r = named("eth0");
    r.u.ivalue = DUNEOS_IF_METHOD_NONE;
    CHECK_INT(sioc(fd, DUNEOS_SIOCSIFMETHOD, &r), 0);
    CHECK_INT(netdev_info(H_eth, &in), 0);
    CHECK_INT(in.method, NETDEV_ADDR_NONE);
    CHECK_INT(in.ip, 0);

    /* An unknown interface; an unknown request still reaches lwIP. */
    r = named("nope0");
    CHECK_INT(sioc(fd, DUNEOS_SIOCGIFFLAGS, &r), -ENODEV);
    r = named("nope0");
    CHECK_INT(sioc(fd, DUNEOS_SIOCSIFMETRIC, &r), -ENODEV);

    int before = lwip_ioctl_calls;
    int arg = 1;
    CHECK_INT(duneos_vfs_ioctl(&g_v, fd, 0x8004667e, &arg), 0);
    CHECK_INT(lwip_ioctl_calls, before + 1);
    CHECK_INT(lwip_ioctl_last, (int)0x8004667e);

    /* Neither a null nor a bad argument reaches the registry. */
    CHECK_INT(duneos_vfs_ioctl(&g_v, fd, DUNEOS_SIOCGIFFLAGS, NULL), -EFAULT);
    CHECK_INT(duneos_vfs_close(&g_v, fd), 0);
}

/* AC11: the writes need NET_ADMIN at call time, one klog_w each; the reads need NET alone. */
static void test_net_admin_is_judged_at_call_time(void)
{
    reset();
    netdev_fixture();
    int fd = mksock();
    CHECK_INT(netdev_set_addr(H_eth, IP4(10, 0, 0, 2), MASK24), 0);
    g_perms = DUNEOS_PERM_NET;

    static const int writes[] = {
        DUNEOS_SIOCSIFADDR, DUNEOS_SIOCSIFNETMASK, DUNEOS_SIOCSIFMETRIC, DUNEOS_SIOCSIFFLAGS,
        DUNEOS_SIOCSIFMETHOD, DUNEOS_SIOCSDHCPSTART, DUNEOS_SIOCSDHCPSTOP, DUNEOS_SIOCGDHCPLEASE,
    };
    for (size_t i = 0; i < sizeof(writes) / sizeof(writes[0]); i++) {
        struct duneos_ifreq r = named("eth0");
        r.u.in.sin_family = 2;
        r.u.in.sin_addr   = IP4(10, 0, 5, 5);
        g_warns = 0;
        CHECK_INT(sioc(fd, writes[i], &r), -EPERM);
        CHECK_INT(g_warns, 1);
    }
    struct duneos_rtentry rt;
    for (int k = 0; k < 2; k++) {
        memset(&rt, 0, sizeof(rt));
        g_warns = 0;
        CHECK_INT(duneos_vfs_ioctl(&g_v, fd, k ? DUNEOS_SIOCDELRT : DUNEOS_SIOCADDRT, &rt), -EPERM);
        CHECK_INT(g_warns, 1);
    }
    netdev_info_t in;
    CHECK_INT(netdev_info(H_eth, &in), 0);
    CHECK_INT(in.ip, IP4(10, 0, 0, 2));
    CHECK_INT(in.metric, 100);
    CHECK(!in.dhcps);

    static const int reads[] = {
        DUNEOS_SIOCGIFFLAGS, DUNEOS_SIOCGIFADDR, DUNEOS_SIOCGIFNETMASK, DUNEOS_SIOCGIFMETRIC,
        DUNEOS_SIOCGIFMTU, DUNEOS_SIOCGIFHWADDR, DUNEOS_SIOCGIFINDEX, DUNEOS_SIOCGIFMETHOD,
    };
    g_warns = 0;
    for (size_t i = 0; i < sizeof(reads) / sizeof(reads[0]); i++) {
        struct duneos_ifreq r = named("eth0");
        CHECK_INT(sioc(fd, reads[i], &r), 0);
    }
    CHECK_INT(g_warns, 0);

    g_perms = 0;
    struct duneos_ifreq r = named("eth0");
    g_warns = 0;
    CHECK_INT(sioc(fd, DUNEOS_SIOCGIFFLAGS, &r), -EPERM);
    CHECK_INT(g_warns, 1);
    g_perms = ~0u;
    CHECK_INT(duneos_vfs_close(&g_v, fd), 0);
}

/* AC14: only the default route of one interface exists. */
static void test_route_ioctls(void)
{
    reset();
    netdev_fixture();
    int fd = mksock();
    CHECK_INT(netdev_set_addr(H_eth, IP4(10, 0, 0, 2), MASK24), 0);
    CHECK_INT(netdev_set_carrier(H_eth, true), 0);
    CHECK_INT(netdev_set_addr(H_wlan, IP4(192, 168, 1, 50), MASK24), 0);
    CHECK_INT(netdev_set_gateway(H_wlan, IP4(192, 168, 1, 1)), 0);
    CHECK_INT(netdev_set_carrier(H_wlan, true), 0);

    /* The default route has no ioctl: the route table file is the interface. */
    uint32_t gw = 0;
    CHECK_INT(netdev_default(&gw), H_wlan);
    CHECK_INT(gw, IP4(192, 168, 1, 1));

    char dev[] = "eth0";
    struct duneos_rtentry rt;
    memset(&rt, 0, sizeof(rt));
    rt.rt_gateway.sin_family = 2;
    rt.rt_gateway.sin_addr   = IP4(10, 0, 0, 1);
    rt.rt_flags              = DUNEOS_RTF_UP | DUNEOS_RTF_GATEWAY;
    rt.rt_dev                = dev;
    CHECK_INT(duneos_vfs_ioctl(&g_v, fd, DUNEOS_SIOCADDRT, &rt), 0);
    netdev_info_t in;
    CHECK_INT(netdev_info(H_eth, &in), 0);
    CHECK_INT(in.gw, IP4(10, 0, 0, 1));

    /* eth0 (metric 100) now has a gateway and carrier: it is the default. */
    CHECK_INT(netdev_default(&gw), H_eth);
    CHECK_INT(gw, IP4(10, 0, 0, 1));

    /* A destination other than the default is not supported. */
    rt.rt_dst.sin_family = 2;
    rt.rt_dst.sin_addr   = IP4(172, 16, 0, 0);
    CHECK_INT(duneos_vfs_ioctl(&g_v, fd, DUNEOS_SIOCADDRT, &rt), -ENOTSUP);
    CHECK_INT(duneos_vfs_ioctl(&g_v, fd, DUNEOS_SIOCDELRT, &rt), -ENOTSUP);
    rt.rt_dst.sin_addr = 0;

    /* Without an interface name the one whose subnet holds the gateway is chosen. */
    rt.rt_dev = NULL;
    rt.rt_gateway.sin_addr = IP4(192, 168, 1, 254);
    CHECK_INT(duneos_vfs_ioctl(&g_v, fd, DUNEOS_SIOCADDRT, &rt), 0);
    CHECK_INT(netdev_info(H_wlan, &in), 0);
    CHECK_INT(in.gw, IP4(192, 168, 1, 254));
    rt.rt_gateway.sin_addr = IP4(172, 31, 0, 1);
    CHECK_INT(duneos_vfs_ioctl(&g_v, fd, DUNEOS_SIOCADDRT, &rt), -ENETUNREACH);

    /* A named interface does not make an off-link gateway reachable, and a delete must match. */
    rt.rt_dev = dev;
    CHECK_INT(duneos_vfs_ioctl(&g_v, fd, DUNEOS_SIOCADDRT, &rt), -ENETUNREACH);
    rt.rt_gateway.sin_addr = IP4(10, 0, 0, 9);
    CHECK_INT(duneos_vfs_ioctl(&g_v, fd, DUNEOS_SIOCDELRT, &rt), -ESRCH);
    CHECK_INT(netdev_info(H_eth, &in), 0);
    CHECK_INT(in.gw, IP4(10, 0, 0, 1));

    /* The delete clears that interface's gateway, and the default moves on. */
    rt.rt_gateway.sin_addr = 0;
    CHECK_INT(duneos_vfs_ioctl(&g_v, fd, DUNEOS_SIOCDELRT, &rt), 0);
    CHECK_INT(netdev_info(H_eth, &in), 0);
    CHECK_INT(in.gw, 0);
    CHECK_INT(netdev_default(&gw), H_wlan);

    CHECK_INT(netdev_set_carrier(H_wlan, false), 0);
    CHECK_INT(netdev_default(&gw), -ENOENT);
    CHECK_INT(duneos_vfs_close(&g_v, fd), 0);
}

/* NET-CORE-02a: SIOCETHTOOL / ETHTOOL_GLINK reads the registry's carrier on any interface. */
static int ethtool(int fd, const char *name, struct duneos_ethtool_value *ev, void *data_override, bool override)
{
    struct duneos_ifreq r = named(name);
    r.u.data = override ? data_override : ev;
    return sioc(fd, DUNEOS_SIOCETHTOOL, &r);
}

static void test_ethtool_glink_answers_from_the_carrier(void)
{
    reset();
    netdev_fixture();
    int fd = mksock();
    struct duneos_ethtool_value ev = { .cmd = DUNEOS_ETHTOOL_GLINK, .data = 77 };

    CHECK_INT(ethtool(fd, "eth0", &ev, NULL, false), 0);
    CHECK_INT(ev.data, 0);
    CHECK_INT(netdev_set_carrier(H_eth, true), 0);
    ev.data = 77;
    CHECK_INT(ethtool(fd, "eth0", &ev, NULL, false), 0);
    CHECK_INT(ev.data, 1);
    CHECK_INT(ev.cmd, DUNEOS_ETHTOOL_GLINK);

    ev.data = 77;
    CHECK_INT(ethtool(fd, "wlan0", &ev, NULL, false), 0);
    CHECK_INT(ev.data, 0);
    CHECK_INT(netdev_set_carrier(H_wlan, true), 0);
    CHECK_INT(ethtool(fd, "wlan0", &ev, NULL, false), 0);
    CHECK_INT(ev.data, 1);

    ev.data = 0;
    CHECK_INT(ethtool(fd, "lo", &ev, NULL, false), 0);
    CHECK_INT(ev.data, 1);

    CHECK_INT(ethtool(fd, "nope0", &ev, NULL, false), -ENODEV);

    struct duneos_ethtool_value other = { .cmd = 0x1 };
    CHECK_INT(ethtool(fd, "eth0", &other, NULL, false), -EOPNOTSUPP);

    CHECK_INT(ethtool(fd, "eth0", NULL, NULL, true), -EFAULT);
    CHECK_INT(ethtool(fd, "eth0", NULL, (void *)(uintptr_t)0x10, true), -EFAULT);

    g_perms = DUNEOS_PERM_NET;
    ev.data = 77;
    CHECK_INT(ethtool(fd, "eth0", &ev, NULL, false), 0);
    CHECK_INT(ev.data, 1);
    g_perms = 0;
    CHECK_INT(ethtool(fd, "eth0", &ev, NULL, false), -EPERM);
    g_perms = ~0u;

    netdev_set_carrier(H_wlan, false);
    struct duneos_ifreq hw = named("eth0");
    CHECK_INT(sioc(fd, DUNEOS_SIOCGIFHWADDR, &hw), 0);
    CHECK_INT(hw.u.hw.family, DUNEOS_ARPHRD_ETHER);
    CHECK_INT(hw.u.hw.data[5], 3);
    CHECK_INT(duneos_vfs_close(&g_v, fd), 0);
}

/* AC12: a list the app never freed is released by the reap, counted like getaddrinfo's. */
static void test_getifaddrs_lists_are_reclaimed_at_reap(void)
{
    reset();
    netdev_fixture();
    duneos_sock_task_reap(osal_task_current());

    struct duneos_ifaddrs *a = NULL, *b = NULL;
    CHECK_INT(duneos_getifaddrs(&a), 0);
    CHECK_INT(duneos_getifaddrs(&b), 0);
    CHECK(a != NULL && b != NULL);
    duneos_freeifaddrs(a);

    int other;
    CHECK_INT(duneos_sock_task_reap(&other), 0);
    CHECK_INT(duneos_sock_task_reap(osal_task_current()), 1);
    CHECK_INT(duneos_sock_task_reap(osal_task_current()), 0);
}

int main(void)
{
    any_addr.sin_family = AF_INET;
    test_socket_and_accept_return_native_fds();
    test_a_file_fd_is_not_a_socket();
    test_a_full_table_releases_the_lwip_socket();
    test_a_killed_apps_sockets_are_reclaimed();
    test_the_netmem_socket_count_follows_every_close();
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
    test_getsockname_and_getpeername();
    test_sendmsg_and_recvmsg();
    test_a_bad_buffer_is_efault_without_calling_lwip();
    test_two_reads_of_a_socket_never_overlap_in_lwip();
    test_a_second_reader_waits_its_turn();
    test_a_reader_that_is_ended_gives_the_turn_back();
    test_a_close_ends_the_wait_for_the_turn();
    test_a_select_sees_what_another_tasks_read_leaves();
    test_a_stop_ends_a_blocked_recv();
    test_a_stop_ends_a_blocked_accept();
    test_a_blocked_accept_waits_outside_a_section();
    test_the_accepted_fd_is_recorded_inside_the_section();
    test_two_accepters_never_wait_inside_lwip_for_the_connection_the_other_took();
    test_accept_writes_the_apps_address_after_the_claim_and_truncates();
    test_a_stop_ends_a_blocked_connect();
    test_a_stop_ends_a_blocked_send();
    test_a_safe_point_is_taken_before_a_wait_not_after_data();
    test_data_wakes_a_blocked_recv_and_a_connect_completes();
    test_a_reset_during_a_blocking_connect_is_a_refusal();
    test_a_reset_during_a_nonblocking_connect_reads_as_refused_in_so_error();
    test_a_so_error_of_zero_during_the_handshake_keeps_the_refusal();
    test_a_second_connect_or_a_transfer_after_a_refusal_is_refused_too();
    test_a_reset_of_an_established_connection_stays_a_reset();
    test_a_closed_connect_in_progress_leaves_its_handle_clean();
    test_a_reset_after_the_connection_was_used_reads_as_a_reset();
    test_a_full_connect_table_keeps_lwips_reset_for_the_overflow();
    test_a_send_goes_on_until_it_all_moved();
    test_a_blocking_send_survives_room_freed_in_small_pieces();
    test_the_sockets_timeout_and_the_nonblocking_flags_are_kept();
    test_socket_before_lwip_is_enetdown();
    test_addrinfo_lists_are_reclaimed_at_reap();
    test_a_lookup_resolves_the_name_and_builds_the_result_from_the_answer();
    test_a_failed_lookup_fails_and_a_null_host_asks_no_resolver();
    test_a_stop_ends_a_lookup_that_never_answers();
    test_a_late_answer_touches_nothing_of_the_caller();
    test_abandoned_lookups_return_every_byte_once_answered();
    test_a_handled_signal_does_not_end_the_lookup();
    test_an_abandon_between_the_claim_and_the_give_leaves_the_semaphore_alone();
    test_a_lookup_ends_when_the_grace_of_a_delivered_stop_is_over();
    test_a_bad_argument_is_reported_before_a_query();
    test_the_result_carries_every_address_the_canonical_name_and_the_mapping();
    test_a_numeric_or_missing_host_goes_to_lwip_with_the_original_arguments();
    test_a_name_up_to_255_characters_is_resolved();
    test_a_full_addrinfo_table_fails_the_lookup();
    test_a_raw_icmp_reply_wakes_select_and_recvfrom_keeps_the_ip_header();
    test_interface_ioctls_through_a_socket_fd();
    test_net_admin_is_judged_at_call_time();
    test_route_ioctls();
    test_ethtool_glink_answers_from_the_carrier();
    test_getifaddrs_lists_are_reclaimed_at_reap();
    return t_report("test_vfs_socket");
}
