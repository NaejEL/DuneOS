/*
 * test_posix_sock — board check for POSIX-06. `test_posix_sock` brings the
 * network stack up (duneos_wifi_init) and exercises sockets over loopback,
 * 127.0.0.1, through the standard headers alone: TCP listen, connect and accept,
 * getsockname and getpeername, a non-blocking connect finished by poll() and
 * SO_ERROR, FIONREAD, a UDP sendmsg/recvmsg round trip, a recv into an invalid
 * pointer, two threads that read one socket, and getaddrinfo with gai_strerror. With a WiFi association one more
 * line resolves a public name. The last line is `test_posix_sock: <N> checks,
 * <M> failed`. Blocking calls are stop safe points: `sock_smoke &` then
 * `killall sock_smoke` checks that on the board.
 */

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/uio.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <netdb.h>
#include <unistd.h>

#include <duneos/libdune.h>
#include <duneos/wifi.h>

extern int ioctl(int fd, unsigned long request, ...);

#define LINE_MAX_CHARS  120
#define POLL_WAIT_MS    2000
#define ASSOC_WAIT_MS   1000
#define BACKLOG         4
#define PAYLOAD         "hello"
#define PAYLOAD_LEN     5
#define BUF_LEN         16
#define BAD_POINTER     ((void *)1)
#define READERS         2
#define READ_BYTES      64      /* small: the readers change places often */
#define SHARED_BYTES    (32 * 1024)

static int s_checks;
static int s_failed;

static void check(const char *what, int ok)
{
    char line[LINE_MAX_CHARS];
    s_checks++;
    if (!ok) s_failed++;
    int n = snprintf(line, sizeof(line), "%s %s\r\n", ok ? "ok  " : "FAIL", what);
    write(STDOUT_FILENO, line, (size_t)n);
}

static void note(const char *what, int value)
{
    char line[LINE_MAX_CHARS];
    int n = snprintf(line, sizeof(line), "note %s %d\r\n", what, value);
    write(STDOUT_FILENO, line, (size_t)n);
}

static void loopback(struct sockaddr_in *sa, uint16_t port_host_order)
{
    memset(sa, 0, sizeof(*sa));
    sa->sin_family      = AF_INET;
    sa->sin_port        = htons(port_host_order);
    sa->sin_addr.s_addr = htonl(INADDR_LOOPBACK);
}

static int listener(uint16_t *port)
{
    struct sockaddr_in sa;
    loopback(&sa, 0);
    int fd = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (fd < 0) return -1;
    if (bind(fd, (struct sockaddr *)&sa, sizeof(sa)) != 0 || listen(fd, BACKLOG) != 0) {
        close(fd);
        return -1;
    }
    socklen_t len = sizeof(sa);
    if (getsockname(fd, (struct sockaddr *)&sa, &len) != 0) {
        close(fd);
        return -1;
    }
    *port = ntohs(sa.sin_port);
    return fd;
}

static int wait_for(int fd, short events)
{
    struct pollfd p = { .fd = fd, .events = events, .revents = 0 };
    int r = poll(&p, 1, POLL_WAIT_MS);
    return r > 0 && (p.revents & events) ? 1 : 0;
}

static void tcp_checks(void)
{
    uint16_t port = 0;
    int lfd = listener(&port);
    check("listen on 127.0.0.1, an ephemeral port", lfd >= 0 && port != 0);
    if (lfd < 0) return;

    struct sockaddr_in sa;
    loopback(&sa, port);

    int c1 = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    int flags = fcntl(c1, F_GETFL, 0);
    check("fcntl(F_SETFL, O_NONBLOCK)", fcntl(c1, F_SETFL, flags | O_NONBLOCK) == 0);
    int rc = connect(c1, (struct sockaddr *)&sa, sizeof(sa));
    check("non-blocking connect returns EINPROGRESS", rc == -1 && errno == EINPROGRESS);
    check("poll(POLLOUT) finishes the connect", wait_for(c1, POLLOUT));
    int soerr = -1;
    socklen_t sl = sizeof(soerr);
    check("getsockopt(SO_ERROR) == 0",
          getsockopt(c1, SOL_SOCKET, SO_ERROR, &soerr, &sl) == 0 && soerr == 0);

    int a1 = accept(lfd, NULL, NULL);
    check("accept returns the connection", a1 >= 0);

    struct sockaddr_in me, peer;
    socklen_t ml = sizeof(me), pl = sizeof(peer);
    check("getsockname after connect gives a local port",
          getsockname(c1, (struct sockaddr *)&me, &ml) == 0 && ntohs(me.sin_port) != 0);
    check("getpeername gives 127.0.0.1 and the listener's port",
          getpeername(c1, (struct sockaddr *)&peer, &pl) == 0 &&
          peer.sin_addr.s_addr == htonl(INADDR_LOOPBACK) && ntohs(peer.sin_port) == port);
    pl = sizeof(peer);
    check("the accepted end names the same port",
          a1 >= 0 && getsockname(a1, (struct sockaddr *)&peer, &pl) == 0 &&
          ntohs(peer.sin_port) == port);

    int c2 = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    check("blocking connect over loopback", connect(c2, (struct sockaddr *)&sa, sizeof(sa)) == 0);
    int a2 = accept(lfd, NULL, NULL);
    check("a second accept", a2 >= 0);

    check("send", send(c2, PAYLOAD, PAYLOAD_LEN, 0) == PAYLOAD_LEN);
    check("poll(POLLIN) on the other end", a2 >= 0 && wait_for(a2, POLLIN));
    int queued = -1;
    check("ioctl(FIONREAD) reports the queued bytes",
          a2 >= 0 && ioctl(a2, FIONREAD, &queued) == 0 && queued == PAYLOAD_LEN);

    char buf[BUF_LEN];
    check("recv into an invalid pointer is EFAULT",
          a2 >= 0 && recv(a2, BAD_POINTER, 4, 0) == -1 && errno == EFAULT);
    check("recv returns the payload",
          a2 >= 0 && recv(a2, buf, sizeof(buf), 0) == PAYLOAD_LEN &&
          memcmp(buf, PAYLOAD, PAYLOAD_LEN) == 0);
    check("send from an invalid pointer is EFAULT",
          send(c2, BAD_POINTER, 4, 0) == -1 && errno == EFAULT);

    check("getsockname of a non-socket fd is ENOTSOCK",
          getsockname(STDOUT_FILENO, (struct sockaddr *)&me, &ml) == -1 && errno == ENOTSOCK);
    check("getpeername of a closed fd is EBADF",
          getpeername(1000, (struct sockaddr *)&peer, &pl) == -1 && errno == EBADF);

    close(c1);
    close(c2);
    if (a1 >= 0) close(a1);
    if (a2 >= 0) close(a2);
    close(lfd);
}

typedef struct { int fd; long sum; int bytes; } reader_t;

static void *read_to_the_end(void *arg)
{
    reader_t *r = arg;
    unsigned char b[READ_BYTES];
    ssize_t n;
    while ((n = recv(r->fd, b, sizeof(b), 0)) > 0) {
        r->bytes += (int)n;
        for (ssize_t i = 0; i < n; i++) r->sum += b[i];
    }
    return NULL;
}

static void two_reader_checks(void)
{
    uint16_t port = 0;
    int lfd = listener(&port);
    struct sockaddr_in sa;
    loopback(&sa, port);
    int out = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    int in = connect(out, (struct sockaddr *)&sa, sizeof(sa)) == 0 ? accept(lfd, NULL, NULL) : -1;

    reader_t r[READERS] = { { .fd = in }, { .fd = in } };
    pthread_t t[READERS];
    int started = 0;
    while (in >= 0 && started < READERS && pthread_create(&t[started], NULL, read_to_the_end, &r[started]) == 0) started++;
    check("two threads read one socket", started == READERS);

    long sum = 0;
    int sent = 0;
    unsigned char b[READ_BYTES * 4];
    while (started && sent < SHARED_BYTES) {
        for (unsigned i = 0; i < sizeof(b); i++) sum += b[i] = (unsigned char)(sent / 251 + (int)i);
        if (send(out, b, sizeof(b), 0) != (ssize_t)sizeof(b)) break;
        sent += (int)sizeof(b);
    }
    close(out);
    for (int i = 0; i < started; i++) pthread_join(t[i], NULL);
    check("every byte is read, once", sent == SHARED_BYTES && r[0].bytes + r[1].bytes == sent &&
                                      r[0].sum + r[1].sum == sum);
    note("bytes read by the first", r[0].bytes);
    note("bytes read by the second", r[1].bytes);
    if (in >= 0) close(in);
    if (lfd >= 0) close(lfd);
}

static void udp_checks(void)
{
    struct sockaddr_in sa;
    loopback(&sa, 0);
    int srv = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    int cli = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    socklen_t len = sizeof(sa);
    check("udp bind", srv >= 0 && cli >= 0 &&
          bind(srv, (struct sockaddr *)&sa, sizeof(sa)) == 0 &&
          getsockname(srv, (struct sockaddr *)&sa, &len) == 0 && ntohs(sa.sin_port) != 0);

    char one[] = "ab", two[] = "cd";
    struct iovec out[2] = { { one, 2 }, { two, 2 } };
    struct msghdr m;
    memset(&m, 0, sizeof(m));
    m.msg_name    = &sa;
    m.msg_namelen = sizeof(sa);
    m.msg_iov     = out;
    m.msg_iovlen  = 2;
    check("sendmsg of two buffers", sendmsg(cli, &m, 0) == 4);

    char b1[3], b2[8];
    struct iovec in[2] = { { b1, 3 }, { b2, sizeof(b2) } };
    struct sockaddr_in from;
    struct msghdr r;
    memset(&r, 0, sizeof(r));
    r.msg_name    = &from;
    r.msg_namelen = sizeof(from);
    r.msg_iov     = in;
    r.msg_iovlen  = 2;
    ssize_t n = recvmsg(srv, &r, 0);
    check("recvmsg fills both buffers", n == 4 && memcmp(b1, "abc", 3) == 0 && b2[0] == 'd');
    check("recvmsg names the sender", r.msg_namelen >= sizeof(from) &&
          from.sin_family == AF_INET && from.sin_addr.s_addr == htonl(INADDR_LOOPBACK));
    check("recvmsg of a non-socket fd is ENOTSOCK",
          recvmsg(STDOUT_FILENO, &r, 0) == -1 && errno == ENOTSOCK);

    close(srv);
    close(cli);
}

static void resolver_checks(void)
{
    struct addrinfo hints, *res = NULL;
    memset(&hints, 0, sizeof(hints));
    hints.ai_family   = AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    hints.ai_flags    = AI_NUMERICHOST;
    int rc = getaddrinfo("127.0.0.1", "80", &hints, &res);
    check("getaddrinfo of a numeric host", rc == 0 && res != NULL &&
          ((struct sockaddr_in *)res->ai_addr)->sin_port == htons(80));
    if (res) freeaddrinfo(res);

    rc = getaddrinfo("x", "http", NULL, &res);
    check("a named service is EAI_SERVICE", rc == EAI_SERVICE);
    const char *why = gai_strerror(rc);
    check("gai_strerror names it", why != NULL && why[0] != '\0');
    char line[LINE_MAX_CHARS];
    int n = snprintf(line, sizeof(line), "note gai_strerror(%d) = %s\r\n", rc, why);
    write(STDOUT_FILENO, line, (size_t)n);

    struct in_addr lo = { .s_addr = htonl(INADDR_LOOPBACK) };
    check("inet_ntoa", strcmp(inet_ntoa(lo), "127.0.0.1") == 0);

    if (duneos_netif_wait_ip(ASSOC_WAIT_MS) != 0) {
        write(STDOUT_FILENO, "skip getaddrinfo of a public name: not associated\r\n", 51);
        return;
    }
    hints.ai_flags = 0;
    rc = getaddrinfo("example.com", "80", &hints, &res);
    check("getaddrinfo of a public name returns an IPv4 address",
          rc == 0 && res != NULL && res->ai_family == AF_INET);
    if (rc == 0 && res) freeaddrinfo(res);
}

void app_main(void)
{
    int up = duneos_wifi_init();
    note("duneos_wifi_init", up);
    if (up != 0) {
        check("the network stack starts", 0);
    } else {
        tcp_checks();
        two_reader_checks();
        udp_checks();
        resolver_checks();
    }

    char line[LINE_MAX_CHARS];
    int n = snprintf(line, sizeof(line), "test_posix_sock: %d checks, %d failed\r\n",
                     s_checks, s_failed);
    write(STDOUT_FILENO, line, (size_t)n);
    duneos_exit(s_failed ? 1 : 0);
}
