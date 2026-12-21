/* A minimal HTTP/1.0 GET client — see <duneos/httpc.h>. */

#include "duneos/httpc.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ---- the pure part: no socket call below this line until the glue ---------- */

int httpc_url_parse(const char *url, httpc_url_t *out)
{
    static const char scheme[] = "http://";
    if (!url) return -EINVAL;
    if (strncmp(url, scheme, sizeof(scheme) - 1) != 0) {
        const char *colon = strstr(url, "://");
        return colon && colon != url ? -ENOTSUP : -EINVAL;
    }
    const char *p = url + sizeof(scheme) - 1;

    size_t hlen = strcspn(p, ":/");
    if (hlen == 0 || hlen >= HTTPC_HOST_MAX) return -EINVAL;
    httpc_url_t u;
    memset(&u, 0, sizeof(u));
    memcpy(u.host, p, hlen);
    for (size_t i = 0; i < hlen; i++) {
        unsigned char c = (unsigned char)u.host[i];
        if (c <= 0x20 || c == 0x7f || c == '?' || c == '#' || c == '@') return -EINVAL;
    }
    p += hlen;

    u.port = 80;
    if (*p == ':') {
        p++;
        long port = 0;
        size_t digits = 0;
        while (*p >= '0' && *p <= '9') {
            port = port * 10 + (*p++ - '0');
            if (++digits > 5) return -EINVAL;
        }
        if (digits == 0 || port < 1 || port > 65535) return -EINVAL;
        u.port = (uint16_t)port;
    }

    if (*p == '\0') {
        strcpy(u.path, "/");
    } else if (*p == '/') {
        size_t plen = strlen(p);
        if (plen >= HTTPC_PATH_MAX) return -EINVAL;
        for (size_t i = 0; i < plen; i++) {
            if ((unsigned char)p[i] <= 0x20 || (unsigned char)p[i] == 0x7f) return -EINVAL;
        }
        memcpy(u.path, p, plen + 1);
    } else {
        return -EINVAL;
    }
    *out = u;
    return 0;
}

int httpc_format_request(const httpc_url_t *u, char *out, size_t outsz)
{
    int n;
    if (u->port == 80)
        n = snprintf(out, outsz, "GET %s HTTP/1.0\r\nHost: %s\r\nConnection: close\r\n\r\n", u->path, u->host);
    else
        n = snprintf(out, outsz, "GET %s HTTP/1.0\r\nHost: %s:%u\r\nConnection: close\r\n\r\n", u->path,
                     u->host, (unsigned)u->port);
    if (n < 0 || (size_t)n >= outsz) return -E2BIG;
    return n;
}

void httpc_parser_init(httpc_parser_t *p)
{
    memset(p, 0, sizeof(*p));
    p->content_length = -1;
}

static char lower(char c)
{
    return (c >= 'A' && c <= 'Z') ? (char)(c - 'A' + 'a') : c;
}

static bool starts_with_nocase(const char *s, const char *prefix)
{
    for (; *prefix; s++, prefix++) {
        if (lower(*s) != *prefix) return false;
    }
    return true;
}

/* head is NUL-terminated and ends in a blank line. */
static int parse_head(httpc_parser_t *p)
{
    const char *h = p->head;
    if (strncmp(h, "HTTP/1.", 7) != 0 || (h[7] != '0' && h[7] != '1') || h[8] != ' ') return -EPROTO;
    if (h[9] < '0' || h[9] > '9' || h[10] < '0' || h[10] > '9' || h[11] < '0' || h[11] > '9') return -EPROTO;
    p->status = (h[9] - '0') * 100 + (h[10] - '0') * 10 + (h[11] - '0');

    const char *line = strstr(h, "\r\n");
    while (line && line[2] != '\r') {
        line += 2;
        if (starts_with_nocase(line, "content-length:")) {
            const char *v = line + 15;
            while (*v == ' ' || *v == '\t') v++;
            if (*v < '0' || *v > '9') return -EPROTO;
            long n = 0;
            while (*v >= '0' && *v <= '9') {
                n = n * 10 + (*v++ - '0');
                if (n > 0x7fffffffL / 10 - 10) return -EPROTO;
            }
            p->content_length = n;
        }
        line = strstr(line, "\r\n");
    }
    return 0;
}

int httpc_parser_feed(httpc_parser_t *p, const char *data, size_t len, httpc_body_fn fn, void *ctx)
{
    size_t used = 0;
    if (!p->head_done) {
        while (used < len && !p->head_done) {
            if (p->head_len >= HTTPC_HEAD_MAX) return -E2BIG;
            p->head[p->head_len++] = data[used++];
            p->head[p->head_len] = '\0';
            if (p->head_len >= 4 && memcmp(p->head + p->head_len - 4, "\r\n\r\n", 4) == 0) {
                int rc = parse_head(p);
                if (rc != 0) return rc;
                p->head_done = true;
            }
        }
    }
    if (p->head_done && used < len) {
        size_t n = len - used;
        if (fn) {
            int rc = fn(data + used, n, ctx);
            if (rc < 0) return rc;
        }
        p->received += (long)n;
    }
    return 0;
}

int httpc_parser_end(const httpc_parser_t *p)
{
    if (!p->head_done) return -EIO;
    if (p->content_length >= 0 && p->received < p->content_length) return -EIO;
    return 0;
}

int httpc_remaining_ms(int64_t start_ms, int64_t now_ms, int timeout_ms)
{
    int64_t left = start_ms + timeout_ms - now_ms;
    return left > 0 ? (int)left : -ETIMEDOUT;
}

/* ---- the socket glue ------------------------------------------------------- */

#ifndef HTTPC_PURE_ONLY

#include <fcntl.h>
#include <time.h>
#include <unistd.h>

#include "duneos/socket.h"

#ifndef EINPROGRESS
#define EINPROGRESS 119
#endif

static int64_t now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

static int last_errno(void)
{
    return errno > 0 ? errno : EIO;
}

static int resolve(const httpc_url_t *u, struct sockaddr_in *sa)
{
    memset(sa, 0, sizeof(*sa));
    sa->sin_family = AF_INET;
    sa->sin_port = htons(u->port);
    in_addr_t lit = inet_addr(u->host);
    if (lit != (in_addr_t)-1) {
        sa->sin_addr.s_addr = lit;
        return 0;
    }
    struct addrinfo hints, *res = NULL;
    memset(&hints, 0, sizeof(hints));
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    if (getaddrinfo(u->host, NULL, &hints, &res) != 0 || !res) return -EHOSTUNREACH;
    sa->sin_addr = ((struct sockaddr_in *)res->ai_addr)->sin_addr;
    freeaddrinfo(res);
    return 0;
}

static int wait_fd(int fd, bool for_write, int64_t start, int timeout_ms)
{
    int left = httpc_remaining_ms(start, now_ms(), timeout_ms);
    if (left < 0) return left;
    fd_set set;
    FD_ZERO(&set);
    FD_SET(fd, &set);
    struct timeval tv = { .tv_sec = left / 1000, .tv_usec = (left % 1000) * 1000 };
    int r = select(fd + 1, for_write ? NULL : &set, for_write ? &set : NULL, NULL, &tv);
    if (r < 0) return -last_errno();
    return r == 0 ? -ETIMEDOUT : 0;
}

static int connect_within(int fd, const struct sockaddr_in *sa, int64_t start, int timeout_ms)
{
    if (connect(fd, (const struct sockaddr *)sa, sizeof(*sa)) == 0) return 0;
    if (errno != EINPROGRESS && errno != EAGAIN) return -last_errno();
    int rc = wait_fd(fd, true, start, timeout_ms);
    if (rc != 0) return rc;
    int err = 0;
    socklen_t len = sizeof(err);
    if (getsockopt(fd, SOL_SOCKET, SO_ERROR, &err, &len) != 0) return -last_errno();
    return err ? -err : 0;
}

static int send_within(int fd, const char *p, size_t n, int64_t start, int timeout_ms)
{
    while (n > 0) {
        ssize_t w = send(fd, p, n, MSG_DONTWAIT);
        if (w > 0) {
            p += w;
            n -= (size_t)w;
            continue;
        }
        if (w < 0 && errno != EAGAIN) return -last_errno();
        int rc = wait_fd(fd, true, start, timeout_ms);
        if (rc != 0) return rc;
    }
    return 0;
}

int httpc_get(const char *url, int timeout_ms, httpc_body_fn fn, void *ctx, int *status)
{
    httpc_url_t u;
    int rc = httpc_url_parse(url, &u);
    if (rc != 0) return rc;
    char req[HTTPC_HOST_MAX + HTTPC_PATH_MAX + 80];
    int n = httpc_format_request(&u, req, sizeof(req));
    if (n < 0) return n;

    int64_t start = now_ms();
    struct sockaddr_in sa;
    rc = resolve(&u, &sa);
    if (rc != 0) return rc;

    int fd = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (fd < 0) return -last_errno();
    fcntl(fd, F_SETFL, O_NONBLOCK);

    rc = connect_within(fd, &sa, start, timeout_ms);
    if (rc == 0) rc = send_within(fd, req, (size_t)n, start, timeout_ms);

    httpc_parser_t parser;
    httpc_parser_init(&parser);
    while (rc == 0) {
        rc = wait_fd(fd, false, start, timeout_ms);
        if (rc != 0) break;
        char buf[256];
        ssize_t got = recv(fd, buf, sizeof(buf), MSG_DONTWAIT);
        if (got == 0) {
            rc = httpc_parser_end(&parser);
            break;
        }
        if (got < 0) {
            if (errno == EAGAIN) continue;
            rc = -last_errno();
            break;
        }
        rc = httpc_parser_feed(&parser, buf, (size_t)got, fn, ctx);
    }
    close(fd);
    if (status) *status = parser.head_done ? parser.status : 0;
    return rc;
}

#endif /* HTTPC_PURE_ONLY */
