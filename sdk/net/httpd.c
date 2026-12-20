/* Small HTTP/1.1 server — see <duneos/httpd.h>. */

#include "duneos/httpd.h"

#include <errno.h>
#include <stdio.h>
#include <string.h>

/* ---- the pure part: no socket call below this line until the glue ---------- */

void httpd_request_init(httpd_request_t *r)
{
    memset(r, 0, sizeof(*r));
    r->path  = "";
    r->query = "";
}

static int hex_digit(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

int httpd_percent_decode(const char *src, size_t n, char *dst, size_t dstsz)
{
    if (dstsz == 0) return -E2BIG;

    size_t w = 0;
    for (size_t i = 0; i < n; i++) {
        char c = src[i];
        if (c == '%') {
            if (i + 2 >= n) return -EINVAL;
            int hi = hex_digit(src[i + 1]);
            int lo = hex_digit(src[i + 2]);
            if (hi < 0 || lo < 0 || (hi == 0 && lo == 0)) return -EINVAL;
            c = (char)(hi << 4 | lo);
            i += 2;
        } else if (c == '+') {
            c = ' ';
        }
        if (w + 1 >= dstsz) return -E2BIG;
        dst[w++] = c;
    }
    dst[w] = '\0';
    return (int)w;
}

const char *httpd_reason(int status)
{
    switch (status) {
    case 200: return "OK";
    case 400: return "Bad Request";
    case 404: return "Not Found";
    case 405: return "Method Not Allowed";
    case 408: return "Request Timeout";
    case 431: return "Request Header Fields Too Large";
    case 500: return "Internal Server Error";
    default:  return "";
    }
}

static bool is_token_char(char c)
{
    return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ||
           c == '-' || c == '_' || c == '.';
}

static const char *find_blank_line(const char *buf, size_t from, size_t len)
{
    for (size_t i = from; i + 4 <= len; i++) {
        if (buf[i] == '\r' && buf[i + 1] == '\n' && buf[i + 2] == '\r' && buf[i + 3] == '\n')
            return buf + i;
    }
    return NULL;
}

static int parse_request_line(httpd_request_t *r, char *line, size_t line_len)
{
    char *end = line + line_len;
    char *sp1 = memchr(line, ' ', line_len);
    if (!sp1 || sp1 == line) return 400;

    char *target = sp1 + 1;
    char *sp2 = memchr(target, ' ', (size_t)(end - target));
    if (!sp2 || sp2 == target) return 400;

    const char *version = sp2 + 1;
    if ((size_t)(end - version) != 8 || memcmp(version, "HTTP/1.", 7) != 0 ||
        (version[7] != '0' && version[7] != '1'))
        return 400;

    if (*target != '/') return 400;
    for (const char *p = target; p < sp2; p++) {
        if ((unsigned char)*p <= 0x20 || (unsigned char)*p == 0x7f) return 400;
    }
    for (const char *p = line; p < sp1; p++) {
        if (!is_token_char(*p)) return 400;
    }

    size_t mlen = (size_t)(sp1 - line);
    if (mlen == 3 && memcmp(line, "GET", 3) == 0)       r->method = HTTPD_GET;
    else if (mlen == 4 && memcmp(line, "HEAD", 4) == 0) r->method = HTTPD_HEAD;
    else return 405;

    *sp1 = '\0';
    *sp2 = '\0';
    char *q = memchr(target, '?', (size_t)(sp2 - target));
    r->path  = target;
    r->query = sp2;
    if (q) {
        *q = '\0';
        r->query = q + 1;
    }
    return HTTPD_FEED_DONE;
}

int httpd_request_feed(httpd_request_t *r, const char *data, size_t len)
{
    if (r->done) return HTTPD_FEED_DONE;

    size_t room = HTTPD_MAX_REQUEST - r->len;
    size_t take = len < room ? len : room;
    size_t scan_from = r->len >= 3 ? r->len - 3 : 0;
    memcpy(r->buf + r->len, data, take);
    r->len += take;
    r->buf[r->len] = '\0';

    const char *blank = find_blank_line(r->buf, scan_from, r->len);
    if (!blank) return r->len >= HTTPD_MAX_REQUEST ? 431 : HTTPD_FEED_MORE;

    char *eol = memchr(r->buf, '\r', (size_t)(blank - r->buf) + 1);
    int rc = parse_request_line(r, r->buf, (size_t)(eol - r->buf));
    if (rc == HTTPD_FEED_DONE) r->done = true;
    return rc;
}

int httpd_query_get(const httpd_request_t *r, const char *name, char *out, size_t outsz)
{
    if (!name || !out) return -EINVAL;

    size_t nlen = strlen(name);
    const char *p = r->query;
    while (*p) {
        const char *amp = strchr(p, '&');
        size_t plen = amp ? (size_t)(amp - p) : strlen(p);
        const char *eq = memchr(p, '=', plen);
        size_t klen = eq ? (size_t)(eq - p) : plen;
        if (klen == nlen && memcmp(p, name, nlen) == 0) {
            const char *v = eq ? eq + 1 : p + plen;
            size_t vlen = eq ? plen - klen - 1 : 0;
            return httpd_percent_decode(v, vlen, out, outsz);
        }
        p += plen;
        if (*p == '&') p++;
    }
    return -ENOENT;
}

int httpd_format_head(char *out, size_t outsz, int status, const char *content_type,
                      size_t body_len)
{
    size_t w = 0;
    int n = snprintf(out, outsz, "HTTP/1.1 %d %s\r\n", status, httpd_reason(status));
    if (n < 0 || (size_t)n >= outsz) return -E2BIG;
    w += (size_t)n;

    if (status == 405) {
        n = snprintf(out + w, outsz - w, "Allow: GET, HEAD\r\n");
        if (n < 0 || (size_t)n >= outsz - w) return -E2BIG;
        w += (size_t)n;
    }
    if (content_type) {
        n = snprintf(out + w, outsz - w, "Content-Type: %s\r\n", content_type);
        if (n < 0 || (size_t)n >= outsz - w) return -E2BIG;
        w += (size_t)n;
    }
    n = snprintf(out + w, outsz - w, "Content-Length: %lu\r\nConnection: close\r\n\r\n",
                 (unsigned long)body_len);
    if (n < 0 || (size_t)n >= outsz - w) return -E2BIG;
    return (int)(w + (size_t)n);
}

int httpd_routes_add(httpd_routes_t *t, const char *path, httpd_handler_t fn, void *ctx)
{
    if (!path || path[0] != '/' || !fn) return -EINVAL;
    if (t->n >= HTTPD_MAX_ROUTES) return -ENOSPC;
    t->route[t->n].path = path;
    t->route[t->n].fn   = fn;
    t->route[t->n].ctx  = ctx;
    t->n++;
    return 0;
}

void httpd_dispatch(const httpd_routes_t *t, const httpd_request_t *req, httpd_response_t *resp)
{
    resp->status       = 200;
    resp->content_type = "text/plain";
    resp->body         = NULL;
    resp->body_len     = 0;

    for (int i = 0; i < t->n; i++) {
        if (strcmp(t->route[i].path, req->path) != 0) continue;
        t->route[i].fn(req, resp, t->route[i].ctx);
        if (resp->status == 0) resp->status = 200;
        return;
    }
    resp->status = 404;
}

/* ---- the socket glue ------------------------------------------------------- */

#ifndef HTTPD_PURE_ONLY

#include <time.h>
#include <unistd.h>

#include "duneos/socket.h"

#define HTTPD_SEND_TIMEOUT_MS 2000
#define HTTPD_HEAD_MAX        256
#define HTTPD_READ_CHUNK      256
#define HTTPD_BACKLOG         4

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

void httpd_init(httpd_t *s)
{
    memset(s, 0, sizeof(*s));
    s->listen_fd = -1;
    for (int i = 0; i < HTTPD_MAX_CONNECTIONS; i++) s->conn[i].fd = -1;
}

int httpd_route(httpd_t *s, const char *path, httpd_handler_t fn, void *ctx)
{
    return httpd_routes_add(&s->routes, path, fn, ctx);
}

int httpd_listen(httpd_t *s, uint16_t port)
{
    int fd = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (fd < 0) return -last_errno();

    int one = 1;
    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));

    struct sockaddr_in sa;
    memset(&sa, 0, sizeof(sa));
    sa.sin_family      = AF_INET;
    sa.sin_port        = htons(port);
    sa.sin_addr.s_addr = htonl(INADDR_ANY);
    if (bind(fd, (struct sockaddr *)&sa, sizeof(sa)) != 0 || listen(fd, HTTPD_BACKLOG) != 0) {
        int e = last_errno();
        close(fd);
        return -e;
    }
    s->listen_fd = fd;
    return 0;
}

static int send_all(int fd, const char *p, size_t n)
{
    int64_t deadline = now_ms() + HTTPD_SEND_TIMEOUT_MS;
    while (n > 0) {
        ssize_t w = send(fd, p, n, MSG_DONTWAIT);
        if (w > 0) {
            p += w;
            n -= (size_t)w;
            continue;
        }
        if (w < 0 && errno != EAGAIN && errno != EWOULDBLOCK) return -last_errno();

        int64_t left = deadline - now_ms();
        if (left <= 0) return -ETIMEDOUT;
        fd_set wr;
        FD_ZERO(&wr);
        FD_SET(fd, &wr);
        struct timeval tv = { .tv_sec = (long)(left / 1000), .tv_usec = (long)(left % 1000) * 1000 };
        if (select(fd + 1, NULL, &wr, NULL, &tv) < 0) return -last_errno();
    }
    return 0;
}

static void answer(httpd_t *s, httpd_conn_t *c, int status)
{
    httpd_response_t resp = { .status = 200, .content_type = "text/plain" };
    if (status == HTTPD_FEED_DONE)
        httpd_dispatch(&s->routes, &c->req, &resp);
    else
        resp.status = status;
    if (resp.status != 200 && !resp.body) {
        resp.body     = httpd_reason(resp.status);
        resp.body_len = strlen(resp.body);
    }

    char head[HTTPD_HEAD_MAX];
    int n = httpd_format_head(head, sizeof(head), resp.status, resp.content_type, resp.body_len);
    if (n < 0) return;
    if (send_all(c->fd, head, (size_t)n) != 0) return;
    bool head_only = status == HTTPD_FEED_DONE && c->req.method == HTTPD_HEAD;
    if (!head_only && resp.body && resp.body_len > 0)
        send_all(c->fd, resp.body, resp.body_len);
}

static void drop(httpd_conn_t *c)
{
    close(c->fd);
    c->fd = -1;
}

static void read_request(httpd_t *s, httpd_conn_t *c, int *served)
{
    char chunk[HTTPD_READ_CHUNK];
    ssize_t n = recv(c->fd, chunk, sizeof(chunk), MSG_DONTWAIT);
    if (n == 0 || (n < 0 && errno != EAGAIN && errno != EWOULDBLOCK)) {
        drop(c);
        return;
    }
    if (n < 0) return;

    int rc = httpd_request_feed(&c->req, chunk, (size_t)n);
    if (rc == HTTPD_FEED_MORE) return;
    answer(s, c, rc);
    drop(c);
    (*served)++;
}

int httpd_poll(httpd_t *s, int timeout_ms)
{
    if (s->listen_fd < 0) return -EBADF;

    fd_set rd;
    FD_ZERO(&rd);
    int maxfd = -1;
    bool free_slot = false;
    int64_t now = now_ms();
    int64_t wait = timeout_ms > 0 ? timeout_ms : 0;

    for (int i = 0; i < HTTPD_MAX_CONNECTIONS; i++) {
        httpd_conn_t *c = &s->conn[i];
        if (c->fd < 0) {
            free_slot = true;
            continue;
        }
        FD_SET(c->fd, &rd);
        if (c->fd > maxfd) maxfd = c->fd;
        int64_t left = c->started_ms + HTTPD_REQUEST_TIMEOUT_MS - now;
        if (left < wait) wait = left > 0 ? left : 0;
    }
    if (free_slot) {
        FD_SET(s->listen_fd, &rd);
        if (s->listen_fd > maxfd) maxfd = s->listen_fd;
    }

    struct timeval tv = { .tv_sec = (long)(wait / 1000), .tv_usec = (long)(wait % 1000) * 1000 };
    int r = select(maxfd + 1, &rd, NULL, NULL, &tv);
    if (r < 0) return -last_errno();

    int served = 0;
    if (r > 0 && free_slot && FD_ISSET(s->listen_fd, &rd)) {
        int fd = accept(s->listen_fd, NULL, NULL);
        if (fd >= 0) {
            for (int i = 0; i < HTTPD_MAX_CONNECTIONS; i++) {
                if (s->conn[i].fd >= 0) continue;
                s->conn[i].fd = fd;
                s->conn[i].started_ms = now_ms();
                httpd_request_init(&s->conn[i].req);
                fd = -1;
                break;
            }
            if (fd >= 0) close(fd);
        }
    }

    for (int i = 0; i < HTTPD_MAX_CONNECTIONS; i++) {
        httpd_conn_t *c = &s->conn[i];
        if (c->fd >= 0 && r > 0 && FD_ISSET(c->fd, &rd)) read_request(s, c, &served);
    }

    now = now_ms();
    for (int i = 0; i < HTTPD_MAX_CONNECTIONS; i++) {
        httpd_conn_t *c = &s->conn[i];
        if (c->fd >= 0 && now - c->started_ms >= HTTPD_REQUEST_TIMEOUT_MS) {
            answer(s, c, 408);
            drop(c);
        }
    }
    return served;
}

void httpd_close(httpd_t *s)
{
    for (int i = 0; i < HTTPD_MAX_CONNECTIONS; i++) {
        if (s->conn[i].fd >= 0) drop(&s->conn[i]);
    }
    if (s->listen_fd >= 0) {
        close(s->listen_fd);
        s->listen_fd = -1;
    }
}

#endif /* HTTPD_PURE_ONLY */
