#pragma once

/*
 * A small HTTP/1.1 server for an app that serves a page to a phone.
 *
 * The app owns the loop: it registers handlers by path, then calls
 * httpd_poll(timeout_ms) from its own loop, so a control loop keeps running
 * between requests. One call accepts, reads and answers whatever is ready and
 * returns within the timeout.
 *
 * Limits, each a named constant below: GET and HEAD only (any other method gets
 * 405), a request line plus headers of at most HTTPD_MAX_REQUEST bytes (431
 * beyond), HTTPD_MAX_CONNECTIONS connections at once, each given
 * HTTPD_REQUEST_TIMEOUT_MS to finish its request. Every response carries
 * Connection: close. No keep-alive, chunked transfer, TLS, WebSocket or request
 * body. The server allocates nothing: an httpd_t is the caller's (static) storage.
 *
 * The parser and the response formatter are pure and host-tested
 * (tests/host/test_httpd.c compiles httpd.c with HTTPD_PURE_ONLY). The socket
 * part is the rest of httpd.c, and reaches the network only through the socket
 * exports an app holding NET already has.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define HTTPD_MAX_REQUEST        1024   /* request line + headers, in bytes */
#define HTTPD_MAX_CONNECTIONS    2
#define HTTPD_MAX_ROUTES         8
#define HTTPD_REQUEST_TIMEOUT_MS 5000
#define HTTPD_SEND_TIMEOUT_MS    2000   /* a response that makes no progress this long is dropped */

/* The per-connection buffer a file is streamed through, in bytes (at least 256: the
 * response head is formatted into it first). */
#ifndef HTTPD_FILE_CHUNK
#define HTTPD_FILE_CHUNK         512
#endif

typedef enum {
    HTTPD_GET = 0,
    HTTPD_HEAD,
} httpd_method_t;

/* One request, filled in by httpd_request_feed(). path and query point into buf. */
typedef struct {
    char           buf[HTTPD_MAX_REQUEST + 1];
    size_t         len;
    bool           done;
    httpd_method_t method;
    const char    *path;     /* "/a", the request target up to the '?' */
    const char    *query;    /* "x=1&y=%20b", or "" */
} httpd_request_t;

/* httpd_request_feed() results besides an HTTP status. */
#define HTTPD_FEED_MORE 0   /* the request is not complete yet */
#define HTTPD_FEED_DONE 1   /* complete and parsed: method, path and query are set */

void httpd_request_init(httpd_request_t *r);

/*
 * Where a server listens (NET-SVC-01): "*" or NULL for every address, a dotted IPv4
 * address, or an interface name that getifaddrs() resolves. The parse is pure.
 */
#define HTTPD_IFNAME_MAX 16

typedef enum { HTTPD_LISTEN_ANY = 0, HTTPD_LISTEN_ADDR, HTTPD_LISTEN_IFACE } httpd_listen_kind_t;

typedef struct {
    httpd_listen_kind_t kind;
    uint32_t            addr;                  /* HTTPD_LISTEN_ADDR: network byte order */
    char                ifname[HTTPD_IFNAME_MAX];
} httpd_listen_t;

/* 0, or -EINVAL for an address that is not four octets 0-255, or a name that is not an
 * interface name (a letter, then letters, digits, '.', '_' or '-', 15 at most). */
int httpd_listen_parse(const char *spec, httpd_listen_t *out);

/* `-p`'s argument, after BusyBox httpd: "<port>", "<addr>:<port>" or "<ifname>:<port>".
 * The listen part is written to listen (NULL for a bare port) and the port to *port
 * (1-65535). 0, or -EINVAL. */
int httpd_parse_port_arg(const char *arg, char *listen, size_t listensz, uint16_t *port);

/*
 * Append what a read returned. HTTPD_FEED_MORE or HTTPD_FEED_DONE, or the HTTP
 * status to answer with: 400 (malformed request line), 405 (a method other than
 * GET or HEAD), 431 (more than HTTPD_MAX_REQUEST bytes before the blank line).
 * The result does not depend on how the bytes were split across calls.
 */
int httpd_request_feed(httpd_request_t *r, const char *data, size_t len);

/*
 * Decode %XX escapes and '+' (a space) of src[0..n) into dst. The length written
 * (NUL not counted), -EINVAL for a '%' not followed by two hex digits, -E2BIG
 * when dst (dstsz bytes, NUL included) is too small.
 */
int httpd_percent_decode(const char *src, size_t n, char *dst, size_t dstsz);

/*
 * The decoded value of query parameter `name`: its length, -ENOENT when absent,
 * -EINVAL for a bad escape in that parameter, -E2BIG when out is too small. A
 * parameter with no '=' has the value "".
 */
int httpd_query_get(const httpd_request_t *r, const char *name, char *out, size_t outsz);

/* The reason phrase of an HTTP status this server sends ("" for any other). */
const char *httpd_reason(int status);

/*
 * Format the status line and headers of a response into out: Content-Type,
 * Content-Length, Connection: close, a blank line. The length, or -E2BIG when out
 * is too small. A NULL content_type omits that header.
 */
int httpd_format_head(char *out, size_t outsz, int status, const char *content_type,
                      size_t body_len);

/* What a handler fills in. body is read after the handler returns and before
 * httpd_poll() / httpd_service() returns: static storage or a buffer of the handler's
 * caller. file_path, when set, answers with that file instead of body (see
 * httpd_file_response()); it is read until the response has been sent, so it must
 * stay valid as long as the server runs (a static buffer, not a stack one). */
typedef struct {
    int         status;         /* default 200 */
    const char *content_type;   /* default "text/plain" */
    const char *body;           /* default none */
    size_t      body_len;
    const char *file_path;      /* default none */
} httpd_response_t;

/* The content type of a file name by its extension: .html .js .css .svg .json .png,
 * "application/octet-stream" for any other. */
const char *httpd_content_type_for(const char *path);

/* Answer with the file at `path`: sets file_path and the content type from the
 * extension. The server opens the file after the handler returns, sends its size as
 * Content-Length and streams it in HTTPD_FILE_CHUNK pieces; a file that cannot be
 * opened is answered 404. */
void httpd_file_response(httpd_response_t *resp, const char *path);

typedef void (*httpd_handler_t)(const httpd_request_t *req, httpd_response_t *resp, void *ctx);

typedef struct {
    struct {
        const char     *path;
        httpd_handler_t fn;
        void           *ctx;
    } route[HTTPD_MAX_ROUTES];
    int n;
} httpd_routes_t;

/* Answer `path` (compared whole, query excluded) with fn. The table keeps the
 * pointer. 0, -EINVAL (not a '/' path, NULL fn) or -ENOSPC. */
int httpd_routes_add(httpd_routes_t *t, const char *path, httpd_handler_t fn, void *ctx);

/* Fill *resp for req: the handler of its path, or status 404 when none is
 * registered. A handler that leaves the status 0 means 200. */
void httpd_dispatch(const httpd_routes_t *t, const httpd_request_t *req, httpd_response_t *resp);

#ifndef HTTPD_PURE_ONLY
#include <sys/select.h>

typedef struct {
    int             fd;
    uint32_t        started_ms;
    bool            sending;        /* a file response is being streamed */
    int             file_fd;
    size_t          file_left;
    size_t          out_len, out_off;
    uint32_t        progress_ms;
    /* The request is dead once its answer is chosen, and the chunk buffer is only used
     * from then on: they share the storage. */
    union {
        httpd_request_t req;
        char            out[HTTPD_FILE_CHUNK];
    };
} httpd_conn_t;

typedef struct {
    int          listen_fd;
    httpd_conn_t conn[HTTPD_MAX_CONNECTIONS];
    httpd_routes_t routes;
    char         if_name[HTTPD_IFNAME_MAX];   /* listening on an interface's address: its name */
    uint16_t     if_port;
    uint32_t     if_addr;                     /* the address bound to, or 0 while there is none */
    uint32_t     if_check_ms;
} httpd_t;

/* Reset *s: no listener, no connection, no route. */
void httpd_init(httpd_t *s);

/* httpd_routes_add() on the server's table. */
int httpd_route(httpd_t *s, const char *path, httpd_handler_t fn, void *ctx);

/* Open the listening socket on port. 0 or -errno. */
int httpd_listen(httpd_t *s, uint16_t port);

/*
 * httpd_listen() on a chosen address (see httpd_listen_t). With an interface name that
 * has no address yet it returns 0 and keeps waiting: httpd_poll() binds at the first
 * poll after an address appears, and binds again to the new address after the address
 * changed or was lost. A port in use gives -EADDRINUSE, a malformed listen string
 * -EINVAL.
 */
int httpd_listen_on(httpd_t *s, const char *listen, uint16_t port);

/* True while an interface-bound server has no address to listen on. */
bool httpd_pending(const httpd_t *s);

/*
 * Serve what is ready: accept, read, answer, drop timed-out connections. Waits at
 * most timeout_ms (0 = do not wait). Returns the number of requests answered, or
 * -errno when the wait itself failed (-EINTR when a stop request was delivered:
 * leave the loop; any other error: wait out the interval yourself, do not spin).
 */
int httpd_poll(httpd_t *s, int timeout_ms);

/*
 * The same server in a caller's own wait. httpd_fd_set() adds the listener (while a
 * connection slot is free) and every connection still reading its request to *rd, every
 * connection with a response to send to *wr, and raises *maxfd to the highest fd added.
 * The caller waits in its own select() over those sets and its own fds, then hands the
 * sets back to httpd_service(), which accepts, reads and answers for the fds marked ready,
 * sends the next pieces of every file being streamed (a non-blocking send each time, so
 * a caller whose wait cannot watch a write set may pass an empty one and call again
 * soon: httpd_busy() says when) and drops timed-out connections. It never waits. The
 * number of requests answered, or -EBADF with no listener. Call it at least every
 * HTTPD_REQUEST_TIMEOUT_MS so a timed-out connection is dropped.
 */
void httpd_fd_set(httpd_t *s, fd_set *rd, fd_set *wr, int *maxfd);
int  httpd_service(httpd_t *s, fd_set *rd, fd_set *wr);

/* True while a file is being streamed to a connection. */
bool httpd_busy(const httpd_t *s);

/* Close the listener and every connection. */
void httpd_close(httpd_t *s);
#endif
