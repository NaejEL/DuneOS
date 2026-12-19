#include <arpa/inet.h>
#include <errno.h>
#include <stdint.h>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <poll.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/uio.h>
#include <unistd.h>

#include "../harness/psx.h"

#define POLL_MS 2000
#define BACKLOG 2

static int ready(int fd, short events)
{
    struct pollfd p = { .fd = fd, .events = events };
    return poll(&p, 1, POLL_MS) == 1 && (p.revents & events);
}

static void loopback(struct sockaddr_in *sa, in_port_t port)
{
    memset(sa, 0, sizeof(*sa));
    sa->sin_family = AF_INET;
    sa->sin_port = port;
    sa->sin_addr.s_addr = htonl(INADDR_LOOPBACK);
}

static int listener(int type, struct sockaddr_in *bound)
{
    psx_net_up();
    int fd = socket(AF_INET, type, 0);
    if (fd < 0) return -1;
    loopback(bound, 0);
    socklen_t len = sizeof(*bound);
    if (bind(fd, (struct sockaddr *)bound, sizeof(*bound)) != 0 ||
        (type == SOCK_STREAM && listen(fd, BACKLOG) != 0) ||
        getsockname(fd, (struct sockaddr *)bound, &len) != 0) {
        close(fd);
        return -1;
    }
    return fd;
}

PSX_CASE(sock_tcp_echo, "socket,bind,listen,accept,connect,getsockname,getpeername,send,recv,shutdown")
{
    struct sockaddr_in addr, peer, local;
    socklen_t len = sizeof(peer);
    int srv = listener(SOCK_STREAM, &addr);
    PSX_REQUIRE(srv >= 0);
    PSX_CHECK(addr.sin_port != 0);
    PSX_CHECK(addr.sin_addr.s_addr == htonl(INADDR_LOOPBACK));

    int cli = socket(AF_INET, SOCK_STREAM, 0);
    PSX_REQUIRE(cli >= 0);
    PSX_CHECK(connect(cli, (struct sockaddr *)&addr, sizeof(addr)) == 0);
    PSX_CHECK(ready(srv, POLLIN));
    int conn = accept(srv, (struct sockaddr *)&peer, &len);
    PSX_REQUIRE(conn >= 0);
    PSX_CHECK(peer.sin_family == AF_INET && peer.sin_addr.s_addr == htonl(INADDR_LOOPBACK));

    len = sizeof(local);
    PSX_CHECK(getsockname(cli, (struct sockaddr *)&local, &len) == 0);
    PSX_CHECK(local.sin_port == peer.sin_port);
    len = sizeof(local);
    PSX_CHECK(getpeername(cli, (struct sockaddr *)&local, &len) == 0);
    PSX_CHECK(local.sin_port == addr.sin_port);

    char buf[16];
    PSX_CHECK(send(cli, "ping", 4, 0) == 4);
    PSX_CHECK(ready(conn, POLLIN));
    memset(buf, 0, sizeof(buf));
    PSX_CHECK(recv(conn, buf, sizeof(buf), 0) == 4 && memcmp(buf, "ping", 4) == 0);
    PSX_CHECK(send(conn, "pong!", 5, 0) == 5);
    PSX_CHECK(ready(cli, POLLIN));
    PSX_CHECK(recv(cli, buf, sizeof(buf), 0) == 5 && memcmp(buf, "pong!", 5) == 0);

    PSX_CHECK(shutdown(cli, SHUT_WR) == 0);
    PSX_CHECK(ready(conn, POLLIN));
    PSX_CHECK(recv(conn, buf, sizeof(buf), 0) == 0);
    close(conn);
    close(cli);
    close(srv);
    return PSX_PASS;
}

PSX_CASE(sock_udp, "socket,bind,getsockname,sendto,recvfrom,close")
{
    struct sockaddr_in a, b, from;
    socklen_t len = sizeof(from);
    int sa = listener(SOCK_DGRAM, &a);
    int sb = listener(SOCK_DGRAM, &b);
    PSX_REQUIRE(sa >= 0 && sb >= 0);
    PSX_CHECK(a.sin_port != b.sin_port);
    PSX_CHECK(sendto(sa, "datagram", 8, 0, (struct sockaddr *)&b, sizeof(b)) == 8);
    PSX_CHECK(ready(sb, POLLIN));
    char buf[16];
    memset(buf, 0, sizeof(buf));
    PSX_CHECK(recvfrom(sb, buf, sizeof(buf), 0, (struct sockaddr *)&from, &len) == 8);
    PSX_CHECK(memcmp(buf, "datagram", 8) == 0);
    PSX_CHECK(from.sin_port == a.sin_port);
    close(sa);
    close(sb);
    return PSX_PASS;
}

PSX_CASE(sock_msg, "sendmsg,recvmsg,socket,bind,getsockname")
{
    struct sockaddr_in a, b;
    int sa = listener(SOCK_DGRAM, &a);
    int sb = listener(SOCK_DGRAM, &b);
    PSX_REQUIRE(sa >= 0 && sb >= 0);

    char head[] = "he", tail[] = "llo";
    struct iovec out[2] = { { head, 2 }, { tail, 3 } };
    struct msghdr m;
    memset(&m, 0, sizeof(m));
    m.msg_name = &b;
    m.msg_namelen = sizeof(b);
    m.msg_iov = out;
    m.msg_iovlen = 2;
    PSX_CHECK(sendmsg(sa, &m, 0) == 5);
    PSX_CHECK(ready(sb, POLLIN));

    char one[2], two[8];
    struct iovec in[2] = { { one, sizeof(one) }, { two, sizeof(two) } };
    struct sockaddr_in from;
    memset(&m, 0, sizeof(m));
    m.msg_name = &from;
    m.msg_namelen = sizeof(from);
    m.msg_iov = in;
    m.msg_iovlen = 2;
    PSX_CHECK(recvmsg(sb, &m, 0) == 5);
    PSX_CHECK(memcmp(one, "he", 2) == 0 && memcmp(two, "llo", 3) == 0);
    PSX_CHECK(from.sin_port == a.sin_port);
    close(sa);
    close(sb);
    return PSX_PASS;
}

PSX_CASE(sock_options, "setsockopt,getsockopt,socket,fcntl,accept,recv")
{
    struct sockaddr_in addr;
    int srv = listener(SOCK_STREAM, &addr);
    PSX_REQUIRE(srv >= 0);
    int val = 1, got = 0;
    socklen_t len = sizeof(got);
    PSX_CHECK(setsockopt(srv, SOL_SOCKET, SO_REUSEADDR, &val, sizeof(val)) == 0);
    PSX_CHECK(getsockopt(srv, SOL_SOCKET, SO_REUSEADDR, &got, &len) == 0 && got != 0);
    len = sizeof(got);
    got = 0;
    PSX_CHECK(getsockopt(srv, SOL_SOCKET, SO_TYPE, &got, &len) == 0 && got == SOCK_STREAM);
    len = sizeof(got);
    got = -1;
    PSX_CHECK(getsockopt(srv, SOL_SOCKET, SO_ERROR, &got, &len) == 0 && got == 0);

    int flags = fcntl(srv, F_GETFL);
    PSX_CHECK(flags >= 0);
    PSX_CHECK(fcntl(srv, F_SETFL, flags | O_NONBLOCK) == 0);
    errno = 0;
    PSX_CHECK(accept(srv, NULL, NULL) == -1 && (errno == EAGAIN || errno == EWOULDBLOCK));

    int cli = socket(AF_INET, SOCK_STREAM, 0);
    PSX_REQUIRE(cli >= 0);
    PSX_CHECK(connect(cli, (struct sockaddr *)&addr, sizeof(addr)) == 0);
    flags = fcntl(cli, F_GETFL);
    PSX_CHECK(fcntl(cli, F_SETFL, flags | O_NONBLOCK) == 0);
    char c;
    errno = 0;
    PSX_CHECK(recv(cli, &c, 1, 0) == -1 && (errno == EAGAIN || errno == EWOULDBLOCK));
    close(cli);
    close(srv);
    return PSX_PASS;
}

PSX_CASE(sock_errors, "socket,connect,send,setsockopt,close")
{
    psx_net_up();
    errno = 0;
    PSX_CHECK(socket(AF_INET, 99, 0) == -1 && errno != 0);
    errno = 0;
    char c = 0;
    PSX_CHECK(send(-1, &c, 1, 0) == -1 && errno == EBADF);
    errno = 0;
    PSX_CHECK(setsockopt(-1, SOL_SOCKET, SO_REUSEADDR, &c, sizeof(c)) == -1 && errno == EBADF);
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    PSX_REQUIRE(fd >= 0);
    struct sockaddr_in dead;
    loopback(&dead, htons(1));
    errno = 0;
    PSX_CHECK(connect(fd, (struct sockaddr *)&dead, sizeof(dead)) == -1);
    PSX_CHECK(errno == ECONNREFUSED || errno == ETIMEDOUT || errno == ECONNRESET);
    close(fd);
    return PSX_PASS;
}

PSX_CASE(sock_addr, "inet_addr,inet_ntoa,inet_ntop,inet_pton,htonl,htons,ntohl,ntohs")
{
    PSX_CHECK(inet_addr("127.0.0.1") == htonl(0x7f000001u));
    PSX_CHECK(inet_addr("not an address") == (in_addr_t)-1);
    struct in_addr a;
    a.s_addr = htonl(0x7f000102u);
    PSX_CHECK(strcmp(inet_ntoa(a), "127.0.1.2") == 0);

    struct in_addr p;
    PSX_CHECK(inet_pton(AF_INET, "127.0.0.9", &p) == 1);
    PSX_CHECK(ntohl(p.s_addr) == 0x7f000009u);
    PSX_CHECK(inet_pton(AF_INET, "127.0.0.999", &p) == 0);
    char text[INET_ADDRSTRLEN];
    PSX_CHECK(inet_ntop(AF_INET, &p, text, sizeof(text)) == text);
    PSX_CHECK(strcmp(text, "127.0.0.9") == 0);
    errno = 0;
    PSX_CHECK(inet_ntop(AF_INET, &p, text, 4) == NULL && errno == ENOSPC);
    uint16_t n16 = htons(0x1234);
    uint32_t n32 = htonl(0x01020304u);
    PSX_CHECK(((unsigned char *)&n16)[0] == 0x12 && ((unsigned char *)&n16)[1] == 0x34);
    PSX_CHECK(((unsigned char *)&n32)[0] == 0x01 && ((unsigned char *)&n32)[3] == 0x04);
    PSX_CHECK(ntohs(n16) == 0x1234 && ntohl(n32) == 0x01020304u);
    return PSX_PASS;
}

PSX_CASE(sock_resolve, "getaddrinfo,freeaddrinfo,gai_strerror")
{
    psx_net_up();
    struct addrinfo hints, *res = NULL;
    memset(&hints, 0, sizeof(hints));
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    hints.ai_flags = AI_NUMERICHOST | AI_NUMERICSERV;
    int rc = getaddrinfo("127.0.0.1", "8080", &hints, &res);
    PSX_CHECK(rc == 0 && res != NULL);
    if (res) {
        struct sockaddr_in *sa = (struct sockaddr_in *)res->ai_addr;
        PSX_CHECK(res->ai_family == AF_INET && res->ai_socktype == SOCK_STREAM);
        PSX_CHECK(sa->sin_port == htons(8080));
        PSX_CHECK(sa->sin_addr.s_addr == htonl(INADDR_LOOPBACK));
        freeaddrinfo(res);
    }
    res = NULL;
    rc = getaddrinfo("not-a-number", "80", &hints, &res);
    PSX_CHECK(rc != 0);
    const char *why = gai_strerror(rc);
    PSX_CHECK(why != NULL && why[0] != '\0');
    return PSX_PASS;
}

static const psx_case_t *const s_cases[] = {
    &psx_d_sock_tcp_echo, &psx_d_sock_udp,    &psx_d_sock_msg,
    &psx_d_sock_options,  &psx_d_sock_errors, &psx_d_sock_addr,
    &psx_d_sock_resolve,
};

PSX_MAIN("posixts_sockets", s_cases)
