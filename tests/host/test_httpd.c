/*
 * sdk/net/httpd.c, the pure half: the request parser, the query lookup with
 * percent-decoding and the response formatter, compiled with HTTPD_PURE_ONLY so
 * no socket call is in the binary. The socket glue is the board's.
 */

#include <errno.h>
#include <stdio.h>
#include <string.h>

#include "duneos/httpd.h"
#include "tassert.h"

static int feed_all(httpd_request_t *r, const char *s)
{
    httpd_request_init(r);
    return httpd_request_feed(r, s, strlen(s));
}

static void test_get_with_query(void)
{
    httpd_request_t r;
    CHECK_INT(feed_all(&r, "GET /a?x=1&y=%20b HTTP/1.1\r\nHost: x\r\n\r\n"), HTTPD_FEED_DONE);
    CHECK_INT(r.method, HTTPD_GET);
    CHECK_STR(r.path, "/a");

    char v[16];
    CHECK_INT(httpd_query_get(&r, "x", v, sizeof(v)), 1);
    CHECK_STR(v, "1");
    CHECK_INT(httpd_query_get(&r, "y", v, sizeof(v)), 2);
    CHECK_STR(v, " b");

    CHECK_INT(feed_all(&r, "GET / HTTP/1.0\r\n\r\n"), HTTPD_FEED_DONE);
    CHECK_STR(r.path, "/");
    CHECK_STR(r.query, "");
}

static void test_head_is_accepted(void)
{
    httpd_request_t r;
    CHECK_INT(feed_all(&r, "HEAD /x HTTP/1.1\r\n\r\n"), HTTPD_FEED_DONE);
    CHECK_INT(r.method, HTTPD_HEAD);
    CHECK_STR(r.path, "/x");
}

static void test_other_methods_get_405(void)
{
    httpd_request_t r;
    CHECK_INT(feed_all(&r, "POST /a HTTP/1.1\r\nContent-Length: 3\r\n\r\nabc"), 405);
    CHECK_INT(feed_all(&r, "FOO / HTTP/1.1\r\n\r\n"), 405);
    CHECK_INT(feed_all(&r, "get / HTTP/1.1\r\n\r\n"), 405);
}

static void test_more_than_1024_bytes_get_431(void)
{
    char big[1300];
    int n = snprintf(big, sizeof(big), "GET / HTTP/1.1\r\nX-Pad: ");
    memset(big + n, 'a', 1100);
    memcpy(big + n + 1100, "\r\n\r\n", 5);

    httpd_request_t r;
    CHECK_INT(feed_all(&r, big), 431);

    /* No blank line at all and the buffer full. */
    char nob[2000];
    memset(nob, 'a', sizeof(nob) - 1);
    nob[sizeof(nob) - 1] = '\0';
    CHECK_INT(feed_all(&r, nob), 431);

    /* A request of exactly the limit is fine. */
    char exact[HTTPD_MAX_REQUEST + 1];
    int h = snprintf(exact, sizeof(exact), "GET / HTTP/1.1\r\nX-Pad: ");
    int pad = HTTPD_MAX_REQUEST - h - 4;
    memset(exact + h, 'b', (size_t)pad);
    memcpy(exact + h + pad, "\r\n\r\n", 5);
    CHECK_INT((int)strlen(exact), HTTPD_MAX_REQUEST);
    CHECK_INT(feed_all(&r, exact), HTTPD_FEED_DONE);

    exact[h + pad - 1] = '\0';
    char one_over[HTTPD_MAX_REQUEST + 8];
    snprintf(one_over, sizeof(one_over), "%s%s", exact, "bb\r\n\r\n");
    CHECK_INT(feed_all(&r, one_over), 431);
}

static void test_malformed_request_line_gets_400(void)
{
    httpd_request_t r;
    CHECK_INT(feed_all(&r, "GET\r\n\r\n"), 400);
    CHECK_INT(feed_all(&r, "GET /a\r\n\r\n"), 400);
    CHECK_INT(feed_all(&r, "GET /a HTTP/2.0\r\n\r\n"), 400);
    CHECK_INT(feed_all(&r, "GET a HTTP/1.1\r\n\r\n"), 400);
    CHECK_INT(feed_all(&r, "GET /a HTTP/1.1 extra\r\n\r\n"), 400);
    CHECK_INT(feed_all(&r, "\r\n\r\n"), 400);
    CHECK_INT(feed_all(&r, " / HTTP/1.1\r\n\r\n"), 400);
    CHECK_INT(feed_all(&r, "GET /a\x01 HTTP/1.1\r\n\r\n"), 400);
}

static void test_a_missing_parameter_is_absent(void)
{
    httpd_request_t r;
    char v[8];
    CHECK_INT(feed_all(&r, "GET /a?x=1&flag&e= HTTP/1.1\r\n\r\n"), HTTPD_FEED_DONE);
    CHECK_INT(httpd_query_get(&r, "z", v, sizeof(v)), -ENOENT);
    CHECK_INT(httpd_query_get(&r, "xx", v, sizeof(v)), -ENOENT);
    CHECK_INT(httpd_query_get(&r, "flag", v, sizeof(v)), 0);
    CHECK_STR(v, "");
    CHECK_INT(httpd_query_get(&r, "e", v, sizeof(v)), 0);
    CHECK_INT(httpd_query_get(&r, NULL, v, sizeof(v)), -EINVAL);

    CHECK_INT(feed_all(&r, "GET /a HTTP/1.1\r\n\r\n"), HTTPD_FEED_DONE);
    CHECK_INT(httpd_query_get(&r, "x", v, sizeof(v)), -ENOENT);
}

static void test_a_truncated_percent_escape_is_rejected(void)
{
    char out[16];
    CHECK_INT(httpd_percent_decode("a%2", 3, out, sizeof(out)), -EINVAL);
    CHECK_INT(httpd_percent_decode("%", 1, out, sizeof(out)), -EINVAL);
    CHECK_INT(httpd_percent_decode("%zz", 3, out, sizeof(out)), -EINVAL);
    CHECK_INT(httpd_percent_decode("%00", 3, out, sizeof(out)), -EINVAL);
    CHECK_INT(httpd_percent_decode("a%41+b", 6, out, sizeof(out)), 4);
    CHECK_STR(out, "aA b");
    CHECK_INT(httpd_percent_decode("abcdef", 6, out, 4), -E2BIG);
    CHECK_INT(httpd_percent_decode("", 0, out, 0), -E2BIG);

    httpd_request_t r;
    CHECK_INT(feed_all(&r, "GET /a?x=%2 HTTP/1.1\r\n\r\n"), HTTPD_FEED_DONE);
    CHECK_INT(httpd_query_get(&r, "x", out, sizeof(out)), -EINVAL);
    CHECK_INT(feed_all(&r, "GET /a?x=%41&y=9 HTTP/1.1\r\n\r\n"), HTTPD_FEED_DONE);
    CHECK_INT(httpd_query_get(&r, "y", out, sizeof(out)), 1);
    CHECK_INT(httpd_query_get(&r, "x", out, 1), -E2BIG);
}

static void test_split_input_parses_like_one_read(void)
{
    const char *text = "GET /a?x=1&y=%20b HTTP/1.1\r\nHost: phone\r\nAccept: */*\r\n\r\n";
    size_t len = strlen(text);

    httpd_request_t whole;
    CHECK_INT(feed_all(&whole, text), HTTPD_FEED_DONE);

    for (size_t chunk = 1; chunk <= len; chunk++) {
        httpd_request_t r;
        httpd_request_init(&r);
        int rc = HTTPD_FEED_MORE;
        for (size_t off = 0; off < len && rc == HTTPD_FEED_MORE; off += chunk) {
            size_t n = len - off < chunk ? len - off : chunk;
            rc = httpd_request_feed(&r, text + off, n);
        }
        CHECK_INT(rc, HTTPD_FEED_DONE);
        CHECK_STR(r.path, whole.path);
        CHECK_STR(r.query, whole.query);
        CHECK_INT(r.method, whole.method);
    }

    /* A bad request is bad however it is split. */
    const char *bad = "POST /a HTTP/1.1\r\n\r\n";
    for (size_t chunk = 1; chunk <= strlen(bad); chunk++) {
        httpd_request_t r;
        httpd_request_init(&r);
        int rc = HTTPD_FEED_MORE;
        for (size_t off = 0; off < strlen(bad) && rc == HTTPD_FEED_MORE; off += chunk) {
            size_t n = strlen(bad) - off < chunk ? strlen(bad) - off : chunk;
            rc = httpd_request_feed(&r, bad + off, n);
        }
        CHECK_INT(rc, 405);
    }

    /* A request that is not complete yet asks for more. */
    httpd_request_t r;
    httpd_request_init(&r);
    CHECK_INT(httpd_request_feed(&r, "GET / HTTP/1.1\r\n", 16), HTTPD_FEED_MORE);
}

static void test_the_200_response_is_byte_exact(void)
{
    char out[256];
    int n = httpd_format_head(out, sizeof(out), 200, "text/html", 12);
    const char *want = "HTTP/1.1 200 OK\r\n"
                       "Content-Type: text/html\r\n"
                       "Content-Length: 12\r\n"
                       "Connection: close\r\n"
                       "\r\n";
    CHECK_INT(n, (int)strlen(want));
    CHECK_STR(out, want);

    n = httpd_format_head(out, sizeof(out), 404, NULL, 0);
    CHECK(n > 0);
    CHECK(strstr(out, "HTTP/1.1 404 Not Found\r\n") == out);
    CHECK(strstr(out, "Content-Type") == NULL);
    CHECK(strstr(out, "Content-Length: 0\r\nConnection: close\r\n\r\n") != NULL);

    n = httpd_format_head(out, sizeof(out), 405, "text/plain", 18);
    CHECK(strstr(out, "Allow: GET, HEAD\r\n") != NULL);
    CHECK_INT(httpd_format_head(out, 20, 200, "text/html", 12), -E2BIG);
    CHECK_STR(httpd_reason(431), "Request Header Fields Too Large");
    CHECK_STR(httpd_reason(999), "");
}

static void on_page(const httpd_request_t *req, httpd_response_t *resp, void *ctx)
{
    (void)req;
    resp->status       = 0;
    resp->content_type = "text/html";
    resp->body         = ctx;
    resp->body_len     = 12;
}

static void test_an_unregistered_path_is_404_and_the_limits_are_named(void)
{
    httpd_routes_t t;
    memset(&t, 0, sizeof(t));
    CHECK_INT(httpd_routes_add(&t, "/", on_page, (void *)"DuneOS AP OK\n"), 0);
    CHECK_INT(httpd_routes_add(&t, "nope", on_page, NULL), -EINVAL);
    CHECK_INT(httpd_routes_add(&t, "/x", NULL, NULL), -EINVAL);

    httpd_request_t r;
    httpd_response_t resp;
    CHECK_INT(feed_all(&r, "GET /?a=1 HTTP/1.1\r\n\r\n"), HTTPD_FEED_DONE);
    httpd_dispatch(&t, &r, &resp);
    CHECK_INT(resp.status, 200);
    CHECK_STR(resp.content_type, "text/html");
    CHECK_INT(resp.body_len, 12);

    CHECK_INT(feed_all(&r, "GET /missing HTTP/1.1\r\n\r\n"), HTTPD_FEED_DONE);
    httpd_dispatch(&t, &r, &resp);
    CHECK_INT(resp.status, 404);
    CHECK_STR(httpd_reason(404), "Not Found");

    for (int i = 1; i < HTTPD_MAX_ROUTES; i++) CHECK_INT(httpd_routes_add(&t, "/r", on_page, NULL), 0);
    CHECK_INT(httpd_routes_add(&t, "/r", on_page, NULL), -ENOSPC);

    CHECK_INT(HTTPD_MAX_REQUEST, 1024);
    CHECK_INT(HTTPD_MAX_CONNECTIONS, 2);
}

static void test_listen_spec_parses_any_address_and_interface_forms(void)
{
    httpd_listen_t l;
    CHECK_INT(httpd_listen_parse(NULL, &l), 0);
    CHECK_INT(l.kind, HTTPD_LISTEN_ANY);
    CHECK_INT(httpd_listen_parse("*", &l), 0);
    CHECK_INT(l.kind, HTTPD_LISTEN_ANY);

    CHECK_INT(httpd_listen_parse("192.168.4.1", &l), 0);
    CHECK_INT(l.kind, HTTPD_LISTEN_ADDR);
    CHECK_INT(l.addr, 192u | (168u << 8) | (4u << 16) | (1u << 24));

    CHECK_INT(httpd_listen_parse("ap0", &l), 0);
    CHECK_INT(l.kind, HTTPD_LISTEN_IFACE);
    CHECK_STR(l.ifname, "ap0");
    CHECK_INT(httpd_listen_parse("wlan0", &l), 0);

    const char *bad[] = { "192.168.4", "192.168.4.256", "1.2.3.4.5", "1.2.3.4x", "1..2.3",
                          "-ap0", "ap 0", "ap0:", "abcdefghijklmnop", NULL };
    for (int i = 0; bad[i]; i++) CHECK_INT(httpd_listen_parse(bad[i], &l), -EINVAL);
}

static void test_the_dash_p_argument_splits_a_listen_part_and_a_port(void)
{
    char listen[16];
    uint16_t port = 0;
    CHECK_INT(httpd_parse_port_arg("8080", listen, sizeof(listen), &port), 0);
    CHECK_STR(listen, "");
    CHECK_INT(port, 8080);
    CHECK_INT(httpd_parse_port_arg("ap0:8080", listen, sizeof(listen), &port), 0);
    CHECK_STR(listen, "ap0");
    CHECK_INT(port, 8080);
    CHECK_INT(httpd_parse_port_arg("10.0.0.1:80", listen, sizeof(listen), &port), 0);
    CHECK_STR(listen, "10.0.0.1");
    CHECK_INT(port, 80);

    CHECK_INT(httpd_parse_port_arg("", listen, sizeof(listen), &port), -EINVAL);
    CHECK_INT(httpd_parse_port_arg("ap0:", listen, sizeof(listen), &port), -EINVAL);
    CHECK_INT(httpd_parse_port_arg(":80", listen, sizeof(listen), &port), -EINVAL);
    CHECK_INT(httpd_parse_port_arg("0", listen, sizeof(listen), &port), -EINVAL);
    CHECK_INT(httpd_parse_port_arg("65536", listen, sizeof(listen), &port), -EINVAL);
    CHECK_INT(httpd_parse_port_arg("ap0:80x", listen, sizeof(listen), &port), -EINVAL);
}

int main(void)
{
    test_listen_spec_parses_any_address_and_interface_forms();
    test_the_dash_p_argument_splits_a_listen_part_and_a_port();
    test_get_with_query();
    test_head_is_accepted();
    test_other_methods_get_405();
    test_more_than_1024_bytes_get_431();
    test_malformed_request_line_gets_400();
    test_a_missing_parameter_is_absent();
    test_a_truncated_percent_escape_is_rejected();
    test_split_input_parses_like_one_read();
    test_the_200_response_is_byte_exact();
    test_an_unregistered_path_is_404_and_the_limits_are_named();
    return t_report("test_httpd");
}
