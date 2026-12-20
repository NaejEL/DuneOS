/*
 * sdk/net/httpc.c, the pure half: URL parsing, the request bytes, the response parser fed
 * in pieces and the timeout arithmetic. Compiled with HTTPC_PURE_ONLY: no socket call.
 */
#include <errno.h>
#include <string.h>

#include "duneos/httpc.h"
#include "tassert.h"

typedef struct {
    char   buf[256];
    size_t len;
    int    calls;
    int    fail_at;
} sink_t;

static int sink(const void *data, size_t len, void *ctx)
{
    sink_t *s = ctx;
    s->calls++;
    if (s->fail_at && s->calls == s->fail_at) return -ECANCELED;
    if (s->len + len < sizeof(s->buf)) memcpy(s->buf + s->len, data, len);
    s->len += len;
    return 0;
}

static void test_url(void)
{
    httpc_url_t u;
    CHECK_INT(httpc_url_parse("http://192.168.4.1:8080/c?k=A&s=1", &u), 0);
    CHECK_STR(u.host, "192.168.4.1");
    CHECK_INT(u.port, 8080);
    CHECK_STR(u.path, "/c?k=A&s=1");

    CHECK_INT(httpc_url_parse("http://example.com", &u), 0);
    CHECK_STR(u.host, "example.com");
    CHECK_INT(u.port, 80);
    CHECK_STR(u.path, "/");

    CHECK_INT(httpc_url_parse("http://h/", &u), 0);
    CHECK_STR(u.path, "/");

    CHECK_INT(httpc_url_parse("https://h/", &u), -ENOTSUP);
    CHECK_INT(httpc_url_parse("ftp://h/", &u), -ENOTSUP);
    CHECK_INT(httpc_url_parse("h/x", &u), -EINVAL);
    CHECK_INT(httpc_url_parse("http:///x", &u), -EINVAL);
    CHECK_INT(httpc_url_parse("http://h:/x", &u), -EINVAL);
    CHECK_INT(httpc_url_parse("http://h:0/x", &u), -EINVAL);
    CHECK_INT(httpc_url_parse("http://h:65536/x", &u), -EINVAL);
    CHECK_INT(httpc_url_parse("http://h:80x/x", &u), -EINVAL);
    CHECK_INT(httpc_url_parse("http://h?x", &u), -EINVAL);
    CHECK_INT(httpc_url_parse("http://h/a b", &u), -EINVAL);
    CHECK_INT(httpc_url_parse(NULL, &u), -EINVAL);

    char longpath[200];
    memset(longpath, 'a', sizeof(longpath));
    memcpy(longpath, "http://h/", 9);
    longpath[sizeof(longpath) - 1] = '\0';
    CHECK_INT(httpc_url_parse(longpath, &u), -EINVAL);
}

static void test_request(void)
{
    httpc_url_t u;
    char out[256];
    CHECK_INT(httpc_url_parse("http://10.0.0.2/s?k=A", &u), 0);
    int n = httpc_format_request(&u, out, sizeof(out));
    CHECK_STR(out, "GET /s?k=A HTTP/1.0\r\nHost: 10.0.0.2\r\nConnection: close\r\n\r\n");
    CHECK_INT(n, strlen(out));

    CHECK_INT(httpc_url_parse("http://10.0.0.2:8080/", &u), 0);
    httpc_format_request(&u, out, sizeof(out));
    CHECK_STR(out, "GET / HTTP/1.0\r\nHost: 10.0.0.2:8080\r\nConnection: close\r\n\r\n");

    CHECK_INT(httpc_format_request(&u, out, 20), -E2BIG);
}

static int feed_pieces(const char *resp, size_t step, sink_t *s, httpc_parser_t *p)
{
    httpc_parser_init(p);
    memset(s, 0, sizeof(*s));
    size_t n = strlen(resp);
    for (size_t i = 0; i < n; i += step) {
        size_t take = n - i < step ? n - i : step;
        int rc = httpc_parser_feed(p, resp + i, take, sink, s);
        if (rc != 0) return rc;
    }
    return 0;
}

static void test_response_split_reads(void)
{
    const char *resp = "HTTP/1.0 200 OK\r\nContent-Type: text/plain\r\ncontent-length: 11\r\n\r\nhello world";
    for (size_t step = 1; step <= 12; step++) {
        sink_t s;
        httpc_parser_t p;
        CHECK_INT(feed_pieces(resp, step, &s, &p), 0);
        CHECK_INT(p.status, 200);
        CHECK_INT(p.content_length, 11);
        CHECK_INT(s.len, 11);
        CHECK(memcmp(s.buf, "hello world", 11) == 0);
        CHECK_INT(httpc_parser_end(&p), 0);
    }
}

static void test_cut_short_and_no_length(void)
{
    sink_t s;
    httpc_parser_t p;
    CHECK_INT(feed_pieces("HTTP/1.1 404 Not Found\r\nContent-Length: 20\r\n\r\nshort", 7, &s, &p), 0);
    CHECK_INT(p.status, 404);
    CHECK_INT(httpc_parser_end(&p), -EIO);

    CHECK_INT(feed_pieces("HTTP/1.0 200 OK\r\n\r\nuntil close", 5, &s, &p), 0);
    CHECK_INT(p.content_length, -1);
    CHECK_INT(s.len, 11);
    CHECK_INT(httpc_parser_end(&p), 0);

    CHECK_INT(feed_pieces("HTTP/1.0 200 OK\r\nContent-Le", 5, &s, &p), 0);
    CHECK_INT(httpc_parser_end(&p), -EIO);

    CHECK_INT(feed_pieces("HTTP/1.0 204 No Content\r\nContent-Length: 0\r\n\r\n", 3, &s, &p), 0);
    CHECK_INT(httpc_parser_end(&p), 0);
    CHECK_INT(s.calls, 0);
}

static void test_bad_responses(void)
{
    sink_t s;
    httpc_parser_t p;
    CHECK_INT(feed_pieces("SSH-2.0-x\r\n\r\n", 4, &s, &p), -EPROTO);
    CHECK_INT(feed_pieces("HTTP/1.0 2x0 OK\r\n\r\n", 4, &s, &p), -EPROTO);
    CHECK_INT(feed_pieces("HTTP/1.0 200 OK\r\nContent-Length: x\r\n\r\n", 4, &s, &p), -EPROTO);

    char big[HTTPC_HEAD_MAX + 64];
    memset(big, 'x', sizeof(big));
    memcpy(big, "HTTP/1.0 200 OK\r\nX: ", 20);
    big[sizeof(big) - 1] = '\0';
    CHECK_INT(feed_pieces(big, 50, &s, &p), -E2BIG);

    httpc_parser_init(&p);
    memset(&s, 0, sizeof(s));
    s.fail_at = 1;
    const char *resp = "HTTP/1.0 200 OK\r\nContent-Length: 3\r\n\r\nabc";
    CHECK_INT(httpc_parser_feed(&p, resp, strlen(resp), sink, &s), -ECANCELED);
}

static void test_timeout_arithmetic(void)
{
    CHECK_INT(httpc_remaining_ms(1000, 1000, 500), 500);
    CHECK_INT(httpc_remaining_ms(1000, 1499, 500), 1);
    CHECK_INT(httpc_remaining_ms(1000, 1500, 500), -ETIMEDOUT);
    CHECK_INT(httpc_remaining_ms(1000, 9000, 500), -ETIMEDOUT);
}

int main(void)
{
    test_url();
    test_request();
    test_response_split_reads();
    test_cut_short_and_no_length();
    test_bad_responses();
    test_timeout_arithmetic();
    return t_report("test_httpc");
}
