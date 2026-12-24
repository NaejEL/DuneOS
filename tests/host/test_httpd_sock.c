/*
 * sdk/net/httpd.c, the socket half, compiled as shipped against the host's sockets over
 * 127.0.0.1 (tests/host/stubs/duneos/socket.h): the shared wait (httpd_fd_set +
 * httpd_service) next to httpd_poll, and file responses streamed in chunks.
 */
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "duneos/httpd.h"
#include "duneos/socket.h"
#include "tassert.h"

static int g_count_alloc;
static int g_allocs;
void *__real_malloc(size_t n);
void *__real_calloc(size_t n, size_t m);
void *__real_realloc(void *p, size_t n);
void *__wrap_malloc(size_t n)
{
    if (g_count_alloc) g_allocs++;
    return __real_malloc(n);
}
void *__wrap_calloc(size_t n, size_t m)
{
    if (g_count_alloc) g_allocs++;
    return __real_calloc(n, m);
}
void *__wrap_realloc(void *p, size_t n)
{
    if (g_count_alloc) g_allocs++;
    return __real_realloc(p, n);
}

/* A fake interface table behind getifaddrs: "ap0" has the address the test sets (0: none). */
#include <ifaddrs.h>
static uint32_t g_ap0_addr;

static struct ifaddrs     g_fake_ifa;
static struct sockaddr_in g_fake_sin;

int __wrap_getifaddrs(struct ifaddrs **ifap)
{
    memset(&g_fake_ifa, 0, sizeof(g_fake_ifa));
    memset(&g_fake_sin, 0, sizeof(g_fake_sin));
    g_fake_sin.sin_family = AF_INET;
    g_fake_sin.sin_addr.s_addr = g_ap0_addr;
    g_fake_ifa.ifa_name = (char *)"ap0";
    g_fake_ifa.ifa_addr = g_ap0_addr ? (struct sockaddr *)&g_fake_sin : NULL;
    *ifap = &g_fake_ifa;
    return 0;
}

void __wrap_freeifaddrs(struct ifaddrs *ifa)
{
    (void)ifa;
}

#define BIG 20000

static char g_big_path[64], g_zero_path[64];
static const char *const g_missing = "/nonexistent/test_httpd_sock/none.html";
static httpd_t g_srv;

static int open_fds(void)
{
    int n = 0;
    DIR *d = opendir("/proc/self/fd");
    if (!d) return -1;
    while (readdir(d)) n++;
    closedir(d);
    return n - 1;   /* the directory's own fd is open while it is counted */
}

static unsigned char pat(size_t i)
{
    return (unsigned char)(i * 7u + 3u);
}

static void make_file(char *path, size_t pathsz, size_t size)
{
    snprintf(path, pathsz, "test_httpd_sock.XXXXXX");
    int fd = mkstemp(path);
    CHECK(fd >= 0);
    for (size_t i = 0; i < size; i++) {
        unsigned char b = pat(i);
        CHECK_INT(write(fd, &b, 1), 1);
    }
    close(fd);
}

static void h_mem(const httpd_request_t *req, httpd_response_t *resp, void *ctx)
{
    (void)req;
    (void)ctx;
    resp->content_type = "text/plain";
    resp->body = "hello";
    resp->body_len = 5;
}

static void h_file(const httpd_request_t *req, httpd_response_t *resp, void *ctx)
{
    (void)req;
    httpd_file_response(resp, ctx);
}

static int g_port;

static void start_server(void)
{
    httpd_init(&g_srv);
    CHECK_INT(httpd_route(&g_srv, "/mem", h_mem, NULL), 0);
    CHECK_INT(httpd_route(&g_srv, "/big.html", h_file, g_big_path), 0);
    CHECK_INT(httpd_route(&g_srv, "/zero.json", h_file, g_zero_path), 0);
    CHECK_INT(httpd_route(&g_srv, "/missing.html", h_file, (void *)g_missing), 0);
    CHECK_INT(httpd_listen(&g_srv, 0), 0);
    struct sockaddr_in sa;
    socklen_t len = sizeof(sa);
    CHECK_INT(getsockname(g_srv.listen_fd, (struct sockaddr *)&sa, &len), 0);
    g_port = ntohs(sa.sin_port);
}

static int client_open(const char *target, const char *method)
{
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    struct sockaddr_in sa;
    memset(&sa, 0, sizeof(sa));
    sa.sin_family = AF_INET;
    sa.sin_port = htons((uint16_t)g_port);
    sa.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    CHECK_INT(connect(fd, (struct sockaddr *)&sa, sizeof(sa)), 0);
    char req[128];
    int n = snprintf(req, sizeof(req), "%s %s HTTP/1.1\r\nHost: x\r\n\r\n", method, target);
    CHECK_INT(write(fd, req, (size_t)n), n);
    return fd;
}

typedef struct {
    int    fd;
    char  *buf;
    size_t len, cap;
    bool   eof;
} client_t;

static void client_init(client_t *c, int fd)
{
    c->fd = fd;
    c->cap = BIG + 1024;
    c->buf = __real_malloc(c->cap);
    c->len = 0;
    c->eof = false;
}

/* Runs the server through the shared wait (shared) or httpd_poll until every client saw EOF. */
static void pump_clients(client_t *cl, int n, bool shared)
{
    for (int iter = 0; iter < 4000; iter++) {
        bool all = true;
        for (int i = 0; i < n; i++) all = all && cl[i].eof;
        if (all) return;

        g_count_alloc = 1;
        if (shared) {
            fd_set rd, wr;
            FD_ZERO(&rd);
            FD_ZERO(&wr);
            int maxfd = -1;
            httpd_fd_set(&g_srv, &rd, &wr, &maxfd);
            for (int i = 0; i < n; i++) {
                if (cl[i].eof) continue;
                FD_SET(cl[i].fd, &rd);
                if (cl[i].fd > maxfd) maxfd = cl[i].fd;
            }
            struct timeval tv = { 0, 20000 };
            int r = select(maxfd + 1, &rd, &wr, NULL, &tv);
            CHECK(r >= 0);
            for (int i = 0; i < n; i++) {
                if (cl[i].eof || !FD_ISSET(cl[i].fd, &rd)) continue;
                ssize_t got = read(cl[i].fd, cl[i].buf + cl[i].len, cl[i].cap - cl[i].len);
                if (got <= 0) cl[i].eof = true;
                else cl[i].len += (size_t)got;
            }
            CHECK(httpd_service(&g_srv, &rd, &wr) >= 0);
        } else {
            CHECK(httpd_poll(&g_srv, 10) >= 0);
            for (int i = 0; i < n; i++) {
                if (cl[i].eof) continue;
                fd_set rd;
                FD_ZERO(&rd);
                FD_SET(cl[i].fd, &rd);
                struct timeval tv = { 0, 0 };
                if (select(cl[i].fd + 1, &rd, NULL, NULL, &tv) <= 0) continue;
                ssize_t got = read(cl[i].fd, cl[i].buf + cl[i].len, cl[i].cap - cl[i].len);
                if (got <= 0) cl[i].eof = true;
                else cl[i].len += (size_t)got;
            }
        }
        g_count_alloc = 0;
    }
    CHECK(0);
}

static void client_done(client_t *c)
{
    close(c->fd);
    free(c->buf);
}

static const char *body_of(const client_t *c, size_t *len)
{
    const char *sep = memmem(c->buf, c->len, "\r\n\r\n", 4);
    if (!sep) {
        *len = 0;
        return NULL;
    }
    *len = c->len - (size_t)(sep + 4 - c->buf);
    return sep + 4;
}

static long content_length(const client_t *c)
{
    char *buf = __real_malloc(c->len + 1);
    memcpy(buf, c->buf, c->len);
    buf[c->len] = '\0';
    char *p = strstr(buf, "Content-Length: ");
    long v = p ? atol(p + 16) : -1;
    free(buf);
    return v;
}

static int status_of(const client_t *c)
{
    return c->len > 12 ? atoi(c->buf + 9) : 0;
}

static void check_pattern(const client_t *c, size_t size)
{
    size_t blen;
    const char *b = body_of(c, &blen);
    CHECK_INT(status_of(c), 200);
    CHECK_INT(content_length(c), (long)size);
    CHECK_INT(blen, size);
    bool same = b != NULL && blen == size;
    for (size_t i = 0; same && i < size; i++) same = (unsigned char)b[i] == pat(i);
    CHECK(same);
}

static void test_memory_body_same_bytes_both_paths(void)
{
    client_t a, b;
    client_init(&a, client_open("/mem", "GET"));
    pump_clients(&a, 1, true);
    client_init(&b, client_open("/mem", "GET"));
    pump_clients(&b, 1, false);
    CHECK_INT(a.len, b.len);
    CHECK(a.len > 0 && memcmp(a.buf, b.buf, a.len) == 0);
    size_t blen;
    const char *body = body_of(&a, &blen);
    CHECK(body != NULL && blen == 5 && memcmp(body, "hello", 5) == 0);
    client_done(&a);
    client_done(&b);
}

static void test_idle_service_returns_at_once(void)
{
    fd_set rd, wr;
    FD_ZERO(&rd);
    FD_ZERO(&wr);
    struct timespec t0, t1;
    clock_gettime(CLOCK_MONOTONIC, &t0);
    CHECK_INT(httpd_service(&g_srv, &rd, &wr), 0);
    clock_gettime(CLOCK_MONOTONIC, &t1);
    long us = (t1.tv_sec - t0.tv_sec) * 1000000L + (t1.tv_nsec - t0.tv_nsec) / 1000L;
    CHECK(us < 5000);
}

static void test_big_file_both_paths(void)
{
    for (int shared = 0; shared < 2; shared++) {
        int before = open_fds();
        g_allocs = 0;
        client_t c;
        client_init(&c, client_open("/big.html", "GET"));
        pump_clients(&c, 1, shared != 0);
        check_pattern(&c, BIG);
        CHECK_INT(g_allocs, 0);
        client_done(&c);
        CHECK_INT(open_fds(), before);
    }
}

static void test_zero_byte_file(void)
{
    int before = open_fds();
    client_t c;
    client_init(&c, client_open("/zero.json", "GET"));
    pump_clients(&c, 1, true);
    size_t blen;
    (void)body_of(&c, &blen);
    CHECK_INT(status_of(&c), 200);
    CHECK_INT(content_length(&c), 0);
    CHECK_INT(blen, 0);
    client_done(&c);
    CHECK_INT(open_fds(), before);
}

static void test_two_clients_at_once(void)
{
    int before = open_fds();
    g_allocs = 0;
    client_t c[2];
    client_init(&c[0], client_open("/big.html", "GET"));
    client_init(&c[1], client_open("/big.html", "GET"));
    pump_clients(c, 2, true);
    check_pattern(&c[0], BIG);
    check_pattern(&c[1], BIG);
    CHECK_INT(g_allocs, 0);
    client_done(&c[0]);
    client_done(&c[1]);
    CHECK_INT(open_fds(), before);
}

static void test_missing_file_is_404(void)
{
    int before = open_fds();
    client_t c;
    client_init(&c, client_open("/missing.html", "GET"));
    pump_clients(&c, 1, true);
    CHECK_INT(status_of(&c), 404);
    client_done(&c);
    CHECK_INT(open_fds(), before);
}

static void test_head_of_a_file_has_no_body(void)
{
    int before = open_fds();
    client_t c;
    client_init(&c, client_open("/big.html", "HEAD"));
    pump_clients(&c, 1, true);
    size_t blen;
    (void)body_of(&c, &blen);
    CHECK_INT(status_of(&c), 200);
    CHECK_INT(content_length(&c), BIG);
    CHECK_INT(blen, 0);
    client_done(&c);
    CHECK_INT(open_fds(), before);
}

static void test_a_silent_client_is_timed_out(void)
{
    int before = open_fds();
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    struct sockaddr_in sa;
    memset(&sa, 0, sizeof(sa));
    sa.sin_family = AF_INET;
    sa.sin_port = htons((uint16_t)g_port);
    sa.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    CHECK_INT(connect(fd, (struct sockaddr *)&sa, sizeof(sa)), 0);
    time_t t0 = time(NULL);
    bool dropped = false;
    while (time(NULL) - t0 < HTTPD_REQUEST_TIMEOUT_MS / 1000 + 3 && !dropped) {
        CHECK(httpd_poll(&g_srv, 100) >= 0);
        dropped = g_srv.conn[0].fd < 0 && g_srv.conn[1].fd < 0 && time(NULL) - t0 >= 1;
    }
    CHECK(dropped);
    char buf[128];
    ssize_t got = read(fd, buf, sizeof(buf));
    CHECK(got > 12 && memcmp(buf, "HTTP/1.1 408", 12) == 0);
    close(fd);
    CHECK_INT(open_fds(), before);
}

static void test_content_types(void)
{
    CHECK_STR(httpd_content_type_for("/a/b.html"), "text/html; charset=utf-8");
    CHECK_STR(httpd_content_type_for("x.js"), "text/javascript; charset=utf-8");
    CHECK_STR(httpd_content_type_for("x.css"), "text/css; charset=utf-8");
    CHECK_STR(httpd_content_type_for("x.svg"), "image/svg+xml");
    CHECK_STR(httpd_content_type_for("x.json"), "application/json");
    CHECK_STR(httpd_content_type_for("x.png"), "image/png");
    CHECK_STR(httpd_content_type_for("/a.b/noext"), "application/octet-stream");
}

static uint16_t free_port(void)
{
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    struct sockaddr_in sa;
    memset(&sa, 0, sizeof(sa));
    sa.sin_family = AF_INET;
    sa.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    CHECK_INT(bind(fd, (struct sockaddr *)&sa, sizeof(sa)), 0);
    socklen_t len = sizeof(sa);
    CHECK_INT(getsockname(fd, (struct sockaddr *)&sa, &len), 0);
    close(fd);
    return ntohs(sa.sin_port);
}

static bool answers_on(uint16_t port, httpd_t *srv)
{
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    struct sockaddr_in sa;
    memset(&sa, 0, sizeof(sa));
    sa.sin_family = AF_INET;
    sa.sin_port = htons(port);
    sa.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (connect(fd, (struct sockaddr *)&sa, sizeof(sa)) != 0) {
        close(fd);
        return false;
    }
    const char req[] = "GET /mem HTTP/1.1\r\nHost: x\r\n\r\n";
    CHECK_INT(write(fd, req, sizeof(req) - 1), (int)sizeof(req) - 1);
    for (int i = 0; i < 20; i++) httpd_poll(srv, 20);
    char buf[256];
    ssize_t n = read(fd, buf, sizeof(buf) - 1);
    close(fd);
    if (n <= 0) return false;
    buf[n] = '\0';
    return strstr(buf, "200 OK") != NULL;
}

static void test_listen_on_an_address_an_interface_or_anything(void)
{
    httpd_t srv;
    uint16_t port = free_port();

    httpd_init(&srv);
    CHECK_INT(httpd_route(&srv, "/mem", h_mem, NULL), 0);
    CHECK_INT(httpd_listen_on(&srv, NULL, port), 0);
    CHECK(answers_on(port, &srv));
    httpd_close(&srv);

    CHECK_INT(httpd_listen_on(&srv, "*", port), 0);
    CHECK(answers_on(port, &srv));
    httpd_close(&srv);

    CHECK_INT(httpd_listen_on(&srv, "127.0.0.1", port), 0);
    CHECK(answers_on(port, &srv));
    httpd_close(&srv);

    CHECK_INT(httpd_listen_on(&srv, "not an address", port), -EINVAL);

    g_ap0_addr = htonl(INADDR_LOOPBACK);
    CHECK_INT(httpd_listen_on(&srv, "ap0", port), 0);
    CHECK(!httpd_pending(&srv));
    CHECK(answers_on(port, &srv));
    httpd_close(&srv);
}

static void test_an_interface_without_an_address_binds_at_the_first_poll_after_one_appears(void)
{
    httpd_t srv;
    uint16_t port = free_port();

    g_ap0_addr = 0;
    httpd_init(&srv);
    CHECK_INT(httpd_route(&srv, "/mem", h_mem, NULL), 0);
    CHECK_INT(httpd_listen_on(&srv, "ap0", port), 0);
    CHECK(httpd_pending(&srv));
    CHECK_INT(httpd_poll(&srv, 10), 0);
    CHECK(httpd_pending(&srv));
    CHECK(!answers_on(port, &srv));

    g_ap0_addr = htonl(INADDR_LOOPBACK);
    for (int i = 0; i < 40 && httpd_pending(&srv); i++) httpd_poll(&srv, 20);
    CHECK(!httpd_pending(&srv));
    CHECK(answers_on(port, &srv));

    g_ap0_addr = 0;
    for (int i = 0; i < 80 && !httpd_pending(&srv); i++) httpd_poll(&srv, 20);
    CHECK(httpd_pending(&srv));
    CHECK(!answers_on(port, &srv));
    httpd_close(&srv);
}

static void test_a_port_in_use_is_eaddrinuse(void)
{
    httpd_t a, b;
    uint16_t port = free_port();
    httpd_init(&a);
    httpd_init(&b);
    CHECK_INT(httpd_listen_on(&a, "*", port), 0);
    CHECK_INT(httpd_listen_on(&b, "*", port), -EADDRINUSE);
    CHECK_INT(httpd_listen_on(&b, "127.0.0.1", port), -EADDRINUSE);
    g_ap0_addr = htonl(INADDR_LOOPBACK);
    CHECK_INT(httpd_listen_on(&b, "ap0", port), -EADDRINUSE);
    httpd_close(&a);
    httpd_close(&b);
}

int main(void)
{
    make_file(g_big_path, sizeof(g_big_path), BIG);
    make_file(g_zero_path, sizeof(g_zero_path), 0);
    start_server();

    test_content_types();
    test_idle_service_returns_at_once();
    test_memory_body_same_bytes_both_paths();
    test_big_file_both_paths();
    test_zero_byte_file();
    test_two_clients_at_once();
    test_missing_file_is_404();
    test_head_of_a_file_has_no_body();
    test_a_silent_client_is_timed_out();
    test_listen_on_an_address_an_interface_or_anything();
    test_an_interface_without_an_address_binds_at_the_first_poll_after_one_appears();
    test_a_port_in_use_is_eaddrinuse();

    httpd_close(&g_srv);
    unlink(g_big_path);
    unlink(g_zero_path);
    return t_report("test_httpd_sock");
}
