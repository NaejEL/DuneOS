#pragma once

/*
 * A minimal HTTP/1.0 GET client: `http://host[:port]/path`, the status code, the body
 * handed to a callback as it arrives, a total timeout. No TLS, no redirect, no
 * keep-alive: one connection per request. The host is an IPv4 literal or a name
 * getaddrinfo() resolves.
 *
 * The URL parser, the request formatter and the response parser are pure
 * (tests/host/test_httpc.c compiles httpc.c with HTTPC_PURE_ONLY); httpc_get() is the
 * socket glue over them.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define HTTPC_HOST_MAX 64
#define HTTPC_PATH_MAX 128
#define HTTPC_HEAD_MAX 512   /* the response's status line and headers, in bytes */

typedef struct {
    char     host[HTTPC_HOST_MAX];
    uint16_t port;
    char     path[HTTPC_PATH_MAX];
} httpc_url_t;

/* Parses `http://host[:port][/path]` (port 80 and path "/" by default). 0, -ENOTSUP for
 * any other scheme (https included), -EINVAL for a malformed URL, a port outside 1..65535
 * or a host or path that does not fit. */
int httpc_url_parse(const char *url, httpc_url_t *out);

/* "GET <path> HTTP/1.0\r\nHost: <host>[:port]\r\nConnection: close\r\n\r\n" into out.
 * The length, or -E2BIG. */
int httpc_format_request(const httpc_url_t *u, char *out, size_t outsz);

/* Receives body bytes. A negative return stops the transfer and is returned by it. */
typedef int (*httpc_body_fn)(const void *data, size_t len, void *ctx);

typedef struct {
    char     head[HTTPC_HEAD_MAX + 1];
    size_t   head_len;
    bool     head_done;
    int      status;
    long     content_length;    /* -1 when the response did not say */
    long     received;          /* body bytes delivered */
} httpc_parser_t;

void httpc_parser_init(httpc_parser_t *p);

/* Feeds what a read returned. Header bytes are consumed here and body bytes are passed to
 * fn. 0, -E2BIG (the head did not end within HTTPC_HEAD_MAX), -EPROTO (not an HTTP status
 * line, or a bad Content-Length), or what fn returned. The result does not depend on how
 * the bytes were split. */
int httpc_parser_feed(httpc_parser_t *p, const char *data, size_t len, httpc_body_fn fn, void *ctx);

/* The server closed the connection: 0 for a complete response, -EIO for a response cut
 * short (no head, or fewer body bytes than Content-Length). */
int httpc_parser_end(const httpc_parser_t *p);

/* Milliseconds left of a total timeout that began at start_ms, or -ETIMEDOUT when none. */
int httpc_remaining_ms(int64_t start_ms, int64_t now_ms, int timeout_ms);

#ifndef HTTPC_PURE_ONLY
/*
 * GET `url`. *status gets the HTTP status code and the body goes to fn (NULL: dropped).
 * timeout_ms bounds the whole call, connect included. 0 when a response was received
 * (whatever its status), -ETIMEDOUT, -ECONNREFUSED or another -errno, -EIO for a
 * response cut short.
 */
int httpc_get(const char *url, int timeout_ms, httpc_body_fn fn, void *ctx, int *status);
#endif
