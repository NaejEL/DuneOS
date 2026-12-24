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
    static const uint16_t code[] = { 200, 400, 403, 404, 405, 408, 409, 429, 431, 500 };
    static const char text[] =
        "OK\0Bad Request\0Forbidden\0Not Found\0Method Not Allowed\0Request Timeout\0Conflict\0"
        "Too Many Requests\0Request Header Fields Too Large\0Internal Server Error";
    const char *t = text;
    for (size_t i = 0; i < sizeof(code) / sizeof(code[0]); i++, t += strlen(t) + 1) {
        if (code[i] == status) return t;
    }
    return "";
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
    int n = snprintf(out, outsz, "HTTP/1.1 %d %s\r\n%s%s%s%sContent-Length: %lu\r\nConnection: close\r\n\r\n",
                     status, httpd_reason(status), status == 405 ? "Allow: GET, HEAD\r\n" : "",
                     content_type ? "Content-Type: " : "", content_type ? content_type : "",
                     content_type ? "\r\n" : "", (unsigned long)body_len);
    return n < 0 || (size_t)n >= outsz ? -E2BIG : n;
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

const char *httpd_content_type_for(const char *path)
{
    static const struct {
        const char *ext;
        const char *type;
    } table[] = {
        { ".html", "text/html; charset=utf-8" },
        { ".js",   "text/javascript; charset=utf-8" },
        { ".css",  "text/css; charset=utf-8" },
        { ".svg",  "image/svg+xml" },
        { ".json", "application/json" },
        { ".png",  "image/png" },
    };
    const char *dot = strrchr(path, '.');
    const char *slash = strrchr(path, '/');
    if (dot && (!slash || dot > slash)) {
        for (size_t i = 0; i < sizeof(table) / sizeof(table[0]); i++) {
            if (strcmp(dot, table[i].ext) == 0) return table[i].type;
        }
    }
    return "application/octet-stream";
}

void httpd_file_response(httpd_response_t *resp, const char *path)
{
    resp->file_path    = path;
    resp->content_type = httpd_content_type_for(path);
    resp->body         = NULL;
    resp->body_len     = 0;
}

void httpd_dispatch(const httpd_routes_t *t, const httpd_request_t *req, httpd_response_t *resp)
{
    resp->status       = 200;
    resp->content_type = "text/plain";
    resp->body         = NULL;
    resp->body_len     = 0;
    resp->file_path    = NULL;

    for (int i = 0; i < t->n; i++) {
        if (strcmp(t->route[i].path, req->path) != 0) continue;
        t->route[i].fn(req, resp, t->route[i].ctx);
        if (resp->status == 0) resp->status = 200;
        return;
    }
    resp->status = 404;
}

int httpd_listen_parse(const char *spec, httpd_listen_t *out)
{
    memset(out, 0, sizeof(*out));
    if (!spec || spec[0] == '\0' || strcmp(spec, "*") == 0) {
        out->kind = HTTPD_LISTEN_ANY;
        return 0;
    }
    if (spec[0] >= '0' && spec[0] <= '9') {
        uint32_t addr = 0;
        const char *p = spec;
        for (int octet = 0; octet < 4; octet++) {
            if (*p < '0' || *p > '9') return -EINVAL;
            unsigned v = 0;
            int digits = 0;
            while (*p >= '0' && *p <= '9') {
                v = v * 10 + (unsigned)(*p++ - '0');
                if (++digits > 3 || v > 255) return -EINVAL;
            }
            addr |= (uint32_t)v << (8 * octet);
            if (octet < 3 && *p++ != '.') return -EINVAL;
        }
        if (*p != '\0') return -EINVAL;
        out->kind = HTTPD_LISTEN_ADDR;
        out->addr = addr;
        return 0;
    }
    size_t n = strlen(spec);
    if (n >= HTTPD_IFNAME_MAX) return -EINVAL;
    for (size_t i = 0; i < n; i++) {
        char c = spec[i];
        bool letter = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
        bool other = (c >= '0' && c <= '9') || c == '.' || c == '_' || c == '-';
        if (!(letter || (i > 0 && other))) return -EINVAL;
    }
    out->kind = HTTPD_LISTEN_IFACE;
    memcpy(out->ifname, spec, n + 1);
    return 0;
}

int httpd_parse_port_arg(const char *arg, char *listen, size_t listensz, uint16_t *port)
{
    if (!arg || !arg[0] || !listen || listensz == 0) return -EINVAL;
    const char *colon = strrchr(arg, ':');
    const char *digits = colon ? colon + 1 : arg;
    if (*digits == '\0') return -EINVAL;
    long v = 0;
    int count = 0;
    for (const char *d = digits; *d; d++) {
        if (*d < '0' || *d > '9' || ++count > 5) return -EINVAL;
        v = v * 10 + (*d - '0');
    }
    if (v < 1 || v > 65535) return -EINVAL;
    listen[0] = '\0';
    if (colon) {
        size_t n = (size_t)(colon - arg);
        if (n == 0 || n >= listensz) return -EINVAL;
        memcpy(listen, arg, n);
        listen[n] = '\0';
    }
    *port = (uint16_t)v;
    return 0;
}

/* ---- the socket glue ------------------------------------------------------- */

#ifndef HTTPD_PURE_ONLY

#include <fcntl.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "duneos/socket.h"

#define HTTPD_HEAD_MAX        256
#define HTTPD_READ_CHUNK      256
#define HTTPD_BACKLOG         4
#define HTTPD_PUMP_CHUNKS     4   /* pieces of a file one connection sends per service call */

_Static_assert(HTTPD_FILE_CHUNK >= HTTPD_HEAD_MAX, "the head is formatted into the chunk buffer");

static uint32_t now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint32_t)ts.tv_sec * 1000u + (uint32_t)ts.tv_nsec / 1000000u;
}

static int last_errno(void)
{
    return errno > 0 ? errno : EIO;
}

void httpd_init(httpd_t *s)
{
    memset(s, 0, sizeof(*s));
    s->listen_fd = -1;
    for (int i = 0; i < HTTPD_MAX_CONNECTIONS; i++) {
        s->conn[i].fd = -1;
        s->conn[i].file_fd = -1;
    }
}

int httpd_route(httpd_t *s, const char *path, httpd_handler_t fn, void *ctx)
{
    return httpd_routes_add(&s->routes, path, fn, ctx);
}

static int listen_bound(httpd_t *s, uint32_t addr, uint16_t port)
{
    int fd = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (fd < 0) return -last_errno();

    int one = 1;
    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));

    struct sockaddr_in sa;
    memset(&sa, 0, sizeof(sa));
    sa.sin_family      = AF_INET;
    sa.sin_port        = htons(port);
    sa.sin_addr.s_addr = addr;
    if (bind(fd, (struct sockaddr *)&sa, sizeof(sa)) != 0 || listen(fd, HTTPD_BACKLOG) != 0) {
        int e = last_errno();
        close(fd);
        return -e;
    }
    s->listen_fd = fd;
    return 0;
}

int httpd_listen(httpd_t *s, uint16_t port)
{
    return listen_bound(s, htonl(INADDR_ANY), port);
}

#include <ifaddrs.h>

/* The first IPv4 address of the named interface, or 0. */
static uint32_t iface_addr(const char *name)
{
    struct ifaddrs *list = NULL;
    if (getifaddrs(&list) != 0) return 0;
    uint32_t addr = 0;
    for (const struct ifaddrs *ifa = list; ifa && !addr; ifa = ifa->ifa_next) {
        if (strcmp(ifa->ifa_name, name) != 0 || !ifa->ifa_addr) continue;
        addr = ((const struct sockaddr_in *)ifa->ifa_addr)->sin_addr.s_addr;
    }
    freeifaddrs(list);
    return addr;
}

static void drop(httpd_conn_t *c);

static void listen_close(httpd_t *s)
{
    for (int i = 0; i < HTTPD_MAX_CONNECTIONS; i++) {
        if (s->conn[i].fd >= 0) drop(&s->conn[i]);
    }
    if (s->listen_fd >= 0) {
        close(s->listen_fd);
        s->listen_fd = -1;
    }
}

#define HTTPD_IF_RECHECK_MS 500

/* Binds an interface-bound server when it has an address and none is bound, and rebinds
 * when the address moved. -EADDRINUSE from the rebind is left to the next check. */
static void if_follow(httpd_t *s)
{
    uint32_t now = now_ms();
    if (now - s->if_check_ms < HTTPD_IF_RECHECK_MS) return;
    s->if_check_ms = now;

    uint32_t addr = iface_addr(s->if_name);
    if (addr == s->if_addr && (addr == 0 || s->listen_fd >= 0)) return;

    listen_close(s);
    s->if_addr = 0;
    if (addr == 0) return;
    if (listen_bound(s, addr, s->if_port) == 0) s->if_addr = addr;
}

int httpd_listen_on(httpd_t *s, const char *listen, uint16_t port)
{
    httpd_listen_t spec;
    int rc = httpd_listen_parse(listen, &spec);
    if (rc != 0) return rc;
    s->if_name[0] = '\0';
    if (spec.kind == HTTPD_LISTEN_ANY) return httpd_listen(s, port);
    if (spec.kind == HTTPD_LISTEN_ADDR) return listen_bound(s, spec.addr, port);

    memcpy(s->if_name, spec.ifname, sizeof(s->if_name));
    s->if_port = port;
    s->if_addr = 0;
    s->if_check_ms = now_ms() - HTTPD_IF_RECHECK_MS;
    uint32_t addr = iface_addr(s->if_name);
    if (addr == 0) return 0;
    rc = listen_bound(s, addr, port);
    if (rc != 0) {
        s->if_name[0] = '\0';
        return rc;
    }
    s->if_addr = addr;
    return 0;
}

bool httpd_pending(const httpd_t *s)
{
    return s->if_name[0] != '\0' && s->listen_fd < 0;
}

static int send_all(int fd, const char *p, size_t n)
{
    uint32_t start = now_ms();
    while (n > 0) {
        ssize_t w = send(fd, p, n, MSG_DONTWAIT);
        if (w > 0) {
            p += w;
            n -= (size_t)w;
            continue;
        }
        if (w < 0 && errno != EAGAIN && errno != EWOULDBLOCK) return -last_errno();

        uint32_t used = now_ms() - start;
        if (used >= HTTPD_SEND_TIMEOUT_MS) return -ETIMEDOUT;
        int32_t left = (int32_t)(HTTPD_SEND_TIMEOUT_MS - used);
        fd_set wr;
        FD_ZERO(&wr);
        FD_SET(fd, &wr);
        struct timeval tv = { .tv_sec = left / 1000, .tv_usec = (left % 1000) * 1000 };
        if (select(fd + 1, NULL, &wr, NULL, &tv) < 0) return -last_errno();
    }
    return 0;
}

static void drop(httpd_conn_t *c)
{
    if (c->file_fd >= 0) close(c->file_fd);
    close(c->fd);
    c->fd = -1;
    c->file_fd = -1;
    c->sending = false;
}

/* Starts streaming resp.file_path on c. False when the file cannot be opened. A HEAD
 * request gets the head alone, sent at once. */
static bool begin_file(httpd_conn_t *c, const httpd_response_t *resp, bool head_only)
{
    int fd = open(resp->file_path, O_RDONLY);
    if (fd < 0) return false;
    struct stat st;
    if (fstat(fd, &st) != 0 || st.st_size < 0) {
        close(fd);
        return false;
    }
    int n = httpd_format_head(c->out, sizeof(c->out), resp->status, resp->content_type,
                              (size_t)st.st_size);
    if (n < 0) {
        close(fd);
        return false;
    }
    if (head_only) {
        close(fd);
        send_all(c->fd, c->out, (size_t)n);
        return true;
    }
    c->file_fd    = fd;
    c->file_left  = (size_t)st.st_size;
    c->out_len    = (size_t)n;
    c->out_off    = 0;
    c->sending    = true;
    c->progress_ms = now_ms();
    return true;
}

/* Sends what it can without waiting. False once the response is complete or failed. */
static bool pump(httpd_conn_t *c)
{
    for (int round = 0; round < HTTPD_PUMP_CHUNKS; round++) {
        if (c->out_off < c->out_len) {
            ssize_t w = send(c->fd, c->out + c->out_off, c->out_len - c->out_off, MSG_DONTWAIT);
            if (w < 0) return errno == EAGAIN || errno == EWOULDBLOCK;
            if (w == 0) return false;
            c->out_off += (size_t)w;
            c->progress_ms = now_ms();
            if (c->out_off < c->out_len) return true;
        }
        if (c->file_left == 0) return false;
        size_t want = c->file_left < sizeof(c->out) ? c->file_left : sizeof(c->out);
        ssize_t r = read(c->file_fd, c->out, want);
        if (r <= 0) return false;
        c->out_len = (size_t)r;
        c->out_off = 0;
        c->file_left -= (size_t)r;
    }
    return true;
}

/* Answers c's request. True while a file is still being streamed (the connection stays
 * open); false once the response is out and the connection can be dropped. */
static bool answer(httpd_t *s, httpd_conn_t *c, int status)
{
    httpd_response_t resp = { .status = 200, .content_type = "text/plain" };
    if (status == HTTPD_FEED_DONE)
        httpd_dispatch(&s->routes, &c->req, &resp);
    else
        resp.status = status;
    bool head_only = status == HTTPD_FEED_DONE && c->req.method == HTTPD_HEAD;

    if (resp.file_path) {
        if (begin_file(c, &resp, head_only)) return c->sending;
        resp.status       = 404;
        resp.content_type = "text/plain";
        resp.body         = NULL;
    }
    if (resp.status != 200 && !resp.body) {
        resp.body     = httpd_reason(resp.status);
        resp.body_len = strlen(resp.body);
    }

    char head[HTTPD_HEAD_MAX];
    int n = httpd_format_head(head, sizeof(head), resp.status, resp.content_type, resp.body_len);
    if (n < 0) return false;
    if (send_all(c->fd, head, (size_t)n) != 0) return false;
    if (!head_only && resp.body && resp.body_len > 0)
        send_all(c->fd, resp.body, resp.body_len);
    return false;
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
    (*served)++;
    if (answer(s, c, rc) && pump(c)) return;
    drop(c);
}

void httpd_fd_set(httpd_t *s, fd_set *rd, fd_set *wr, int *maxfd)
{
    bool free_slot = false;
    for (int i = 0; i < HTTPD_MAX_CONNECTIONS; i++) {
        httpd_conn_t *c = &s->conn[i];
        if (c->fd < 0) {
            free_slot = true;
            continue;
        }
        FD_SET(c->fd, c->sending ? wr : rd);
        if (c->fd > *maxfd) *maxfd = c->fd;
    }
    if (free_slot && s->listen_fd >= 0) {
        FD_SET(s->listen_fd, rd);
        if (s->listen_fd > *maxfd) *maxfd = s->listen_fd;
    }
}

bool httpd_busy(const httpd_t *s)
{
    for (int i = 0; i < HTTPD_MAX_CONNECTIONS; i++) {
        if (s->conn[i].fd >= 0 && s->conn[i].sending) return true;
    }
    return false;
}

int httpd_service(httpd_t *s, fd_set *rd, fd_set *wr)
{
    (void)wr;
    if (s->listen_fd < 0) return -EBADF;

    int served = 0;
    if (FD_ISSET(s->listen_fd, rd)) {
        bool free_slot = false;
        for (int i = 0; i < HTTPD_MAX_CONNECTIONS; i++) free_slot = free_slot || s->conn[i].fd < 0;
        int fd = free_slot ? accept(s->listen_fd, NULL, NULL) : -1;
        for (int i = 0; fd >= 0 && i < HTTPD_MAX_CONNECTIONS; i++) {
            if (s->conn[i].fd >= 0) continue;
            httpd_conn_t *c = &s->conn[i];
            c->fd = fd;
            c->file_fd = -1;
            c->sending = false;
            c->started_ms = now_ms();
            httpd_request_init(&c->req);
            fd = -1;
        }
    }

    for (int i = 0; i < HTTPD_MAX_CONNECTIONS; i++) {
        httpd_conn_t *c = &s->conn[i];
        if (c->fd < 0) continue;
        if (c->sending) {
            if (!pump(c)) drop(c);
        } else if (FD_ISSET(c->fd, rd)) {
            read_request(s, c, &served);
        }
    }

    uint32_t now = now_ms();
    for (int i = 0; i < HTTPD_MAX_CONNECTIONS; i++) {
        httpd_conn_t *c = &s->conn[i];
        if (c->fd < 0) continue;
        if (c->sending) {
            if (now - c->progress_ms >= HTTPD_SEND_TIMEOUT_MS) drop(c);
        } else if (now - c->started_ms >= HTTPD_REQUEST_TIMEOUT_MS) {
            answer(s, c, 408);
            drop(c);
        }
    }
    return served;
}

int httpd_poll(httpd_t *s, int timeout_ms)
{
    if (s->if_name[0] != '\0') if_follow(s);
    if (s->listen_fd < 0) {
        if (s->if_name[0] == '\0') return -EBADF;
        int wait = timeout_ms > HTTPD_IF_RECHECK_MS ? HTTPD_IF_RECHECK_MS : (timeout_ms > 0 ? timeout_ms : 0);
        struct timeval idle = { .tv_sec = wait / 1000, .tv_usec = (wait % 1000) * 1000 };
        if (select(0, NULL, NULL, NULL, &idle) < 0) return -last_errno();
        return 0;
    }

    fd_set rd, wr;
    FD_ZERO(&rd);
    FD_ZERO(&wr);
    int maxfd = -1;
    httpd_fd_set(s, &rd, &wr, &maxfd);

    uint32_t now = now_ms();
    int32_t wait = timeout_ms > 0 ? timeout_ms : 0;
    for (int i = 0; i < HTTPD_MAX_CONNECTIONS; i++) {
        const httpd_conn_t *c = &s->conn[i];
        if (c->fd < 0) continue;
        int32_t left = c->sending ? (int32_t)(c->progress_ms + HTTPD_SEND_TIMEOUT_MS - now)
                                  : (int32_t)(c->started_ms + HTTPD_REQUEST_TIMEOUT_MS - now);
        if (left < wait) wait = left > 0 ? left : 0;
    }

    struct timeval tv = { .tv_sec = wait / 1000, .tv_usec = (wait % 1000) * 1000 };
    int r = select(maxfd + 1, &rd, &wr, NULL, &tv);
    if (r < 0) return -last_errno();
    if (r == 0) {
        FD_ZERO(&rd);
        FD_ZERO(&wr);
    }
    return httpd_service(s, &rd, &wr);
}

void httpd_close(httpd_t *s)
{
    listen_close(s);
    s->if_name[0] = '\0';
    s->if_addr = 0;
}

#endif /* HTTPD_PURE_ONLY */
