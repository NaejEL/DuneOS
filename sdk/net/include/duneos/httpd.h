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
 * httpd_poll() returns: static storage or a buffer of the handler's caller. */
typedef struct {
    int         status;         /* default 200 */
    const char *content_type;   /* default "text/plain" */
    const char *body;           /* default none */
    size_t      body_len;
} httpd_response_t;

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
typedef struct {
    int             fd;
    int64_t         started_ms;
    httpd_request_t req;
} httpd_conn_t;

typedef struct {
    int          listen_fd;
    httpd_conn_t conn[HTTPD_MAX_CONNECTIONS];
    httpd_routes_t routes;
} httpd_t;

/* Reset *s: no listener, no connection, no route. */
void httpd_init(httpd_t *s);

/* httpd_routes_add() on the server's table. */
int httpd_route(httpd_t *s, const char *path, httpd_handler_t fn, void *ctx);

/* Open the listening socket on port. 0 or -errno. */
int httpd_listen(httpd_t *s, uint16_t port);

/*
 * Serve what is ready: accept, read, answer, drop timed-out connections. Waits at
 * most timeout_ms (0 = do not wait). Returns the number of requests answered, or
 * -errno when the wait itself failed (-EINTR when a stop request was delivered:
 * leave the loop; any other error: wait out the interval yourself, do not spin).
 */
int httpd_poll(httpd_t *s, int timeout_ms);

/* Close the listener and every connection. */
void httpd_close(httpd_t *s);
#endif
