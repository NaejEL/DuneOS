/*
 * NET-RAM-01: the probe app's pure unit (argument parsing, report line formats),
 * compiled as shipped.
 */
#include <errno.h>
#include <string.h>

#include "probe_core.h"
#include "tassert.h"

static int parse(probe_args_t *a, int argc, char **argv)
{
    return probe_parse(argc, argv, a);
}

static void test_sockets(void)
{
    probe_args_t a;
    char *ok[] = { "test_netmem", "sockets", "tcp", "8" };
    CHECK_INT(parse(&a, 4, ok), 0);
    CHECK_INT(a.mode, PROBE_SOCKETS);
    CHECK_INT(a.tcp, 1);
    CHECK_INT(a.count, 8);

    char *udp[] = { "test_netmem", "sockets", "udp", "1" };
    CHECK_INT(parse(&a, 4, udp), 0);
    CHECK_INT(a.tcp, 0);

    char *bad_kind[] = { "test_netmem", "sockets", "sctp", "1" };
    CHECK_INT(parse(&a, 4, bad_kind), -EINVAL);
    char *zero[] = { "test_netmem", "sockets", "tcp", "0" };
    CHECK_INT(parse(&a, 4, zero), -EINVAL);
    char *many[] = { "test_netmem", "sockets", "tcp", "17" };
    CHECK_INT(parse(&a, 4, many), -EINVAL);
    char *junk[] = { "test_netmem", "sockets", "tcp", "4x" };
    CHECK_INT(parse(&a, 4, junk), -EINVAL);
}

static void test_sink(void)
{
    probe_args_t a;
    char *bare[] = { "test_netmem", "sink" };
    CHECK_INT(parse(&a, 2, bare), 0);
    CHECK_INT(a.port, PROBE_DEFAULT_PORT);
    CHECK_INT(a.seconds, 0);

    char *full[] = { "test_netmem", "sink", "6000", "45" };
    CHECK_INT(parse(&a, 4, full), 0);
    CHECK_INT(a.port, 6000);
    CHECK_INT(a.seconds, 45);

    char *port0[] = { "test_netmem", "sink", "0" };
    CHECK_INT(parse(&a, 3, port0), -EINVAL);
}

static void test_source_and_conns(void)
{
    probe_args_t a;
    char *src[] = { "test_netmem", "source", "192.168.4.2", "5601", "30" };
    CHECK_INT(parse(&a, 5, src), 0);
    CHECK_INT(a.mode, PROBE_SOURCE);
    CHECK_STR(a.host, "192.168.4.2");
    CHECK_INT(a.port, 5601);
    CHECK_INT(a.seconds, 30);

    char *no_time[] = { "test_netmem", "source", "10.0.0.1", "5601", "0" };
    CHECK_INT(parse(&a, 5, no_time), -EINVAL);
    char *host[] = { "test_netmem", "source", "example.com", "5601", "5" };
    CHECK_INT(parse(&a, 5, host), -EINVAL);
    char *long_run[] = { "test_netmem", "source", "10.0.0.1", "5601", "601" };
    CHECK_INT(parse(&a, 5, long_run), -EINVAL);
    char *longest[] = { "test_netmem", "source", "10.0.0.1", "5601", "600" };
    CHECK_INT(parse(&a, 5, longest), 0);
    CHECK_INT(a.seconds, 600);
    CHECK_INT(PROBE_MAX_SECONDS, 600);

    char *conns[] = { "test_netmem", "conns", "10.0.0.1", "5601", "2" };
    CHECK_INT(parse(&a, 5, conns), 0);
    CHECK_INT(a.mode, PROBE_CONNS);
    CHECK_INT(a.count, 2);
    CHECK_INT(a.seconds, 2);
    char *many[] = { "test_netmem", "conns", "10.0.0.1", "5601", "5" };
    CHECK_INT(parse(&a, 5, many), -EINVAL);
}

static void test_no_mode_is_refused(void)
{
    probe_args_t a;
    char *none[] = { "test_netmem" };
    CHECK_INT(parse(&a, 1, none), -EINVAL);
    char *unknown[] = { "test_netmem", "flood" };
    CHECK_INT(parse(&a, 2, unknown), -EINVAL);
}

static void test_the_memory_line_is_parsable(void)
{
    probe_mem_t base = { .free = 60000, .largest = 31744, .low_water = 59000 };
    probe_mem_t now  = { .free = 58000, .largest = 29696, .low_water = 54000 };
    char b[160];
    probe_format_mem(b, sizeof(b), "tcp-open-3", &base, &now);
    CHECK_STR(b, "netmem: tcp-open-3 free=58000 largest=29696 low=54000 "
                 "dfree=-2000 dlargest=-2048 dlow=-5000\r\n");
}

static void test_the_rate_line(void)
{
    char b[96];
    probe_format_rate(b, sizeof(b), "source", 3000000u, 30000u);
    CHECK_STR(b, "netmem: source bytes=3000000 ms=30000 kBps=100\r\n");
    probe_format_rate(b, sizeof(b), "sink", 5, 0);
    CHECK(strstr(b, "kBps=0") != NULL);
}

static void test_an_explicit_peer_leads_the_mode_and_no_peer_keeps_the_old_wait(void)
{
    probe_args_t a;
    char *with[] = { "test_netmem", "--peer", "192.168.4.1", "source", "192.168.4.1", "5601", "30" };
    CHECK_INT(parse(&a, 7, with), 0);
    CHECK_STR(a.peer, "192.168.4.1");
    CHECK_INT(a.mode, PROBE_SOURCE);
    CHECK_INT(a.seconds, 30);

    char *sockets[] = { "test_netmem", "--peer", "10.0.0.2", "sockets", "udp", "1" };
    CHECK_INT(parse(&a, 6, sockets), 0);
    CHECK_STR(a.peer, "10.0.0.2");
    CHECK_INT(a.mode, PROBE_SOCKETS);

    char *without[] = { "test_netmem", "sink", "5601", "10" };
    CHECK_INT(parse(&a, 4, without), 0);
    CHECK_STR(a.peer, "");
}

static void test_a_malformed_peer_is_refused(void)
{
    probe_args_t a;
    char *junk[] = { "test_netmem", "--peer", "gateway", "sink" };
    CHECK_INT(parse(&a, 4, junk), -EINVAL);
    char *short_ip[] = { "test_netmem", "--peer", "10.0.0", "sink" };
    CHECK_INT(parse(&a, 4, short_ip), -EINVAL);
    char *missing[] = { "test_netmem", "--peer" };
    CHECK_INT(parse(&a, 2, missing), -EINVAL);
    char *no_mode[] = { "test_netmem", "--peer", "10.0.0.2" };
    CHECK_INT(parse(&a, 3, no_mode), -EINVAL);
    char *twice[] = { "test_netmem", "--peer", "10.0.0.2", "--peer", "10.0.0.3", "sink" };
    CHECK_INT(parse(&a, 6, twice), -EINVAL);
}

static void test_an_address_is_ready_when_the_station_interface_holds_a_non_zero_one(void)
{
    CHECK(!probe_iface_ready("wlan0", 0));
    CHECK(!probe_iface_ready(NULL, 0x0204A8C0u));
    CHECK(!probe_iface_ready("lo", 0x0100007Fu));
    CHECK(!probe_iface_ready("ap0", 0x0104A8C0u));
    CHECK(probe_iface_ready("wlan0", 0x0204A8C0u));
}

static void test_get_mode_parses_and_builds_its_request(void)
{
    probe_args_t a;
    char *ok[] = { "test_netmem", "get", "192.168.4.1", "80", "/" };
    CHECK_INT(parse(&a, 5, ok), 0);
    CHECK_INT(a.mode, PROBE_GET);
    CHECK_STR(a.path, "/");
    CHECK_INT(a.port, 80);

    char *rel[] = { "test_netmem", "get", "192.168.4.1", "80", "index" };
    CHECK_INT(parse(&a, 5, rel), -EINVAL);
    char *space[] = { "test_netmem", "get", "192.168.4.1", "80", "/a b" };
    CHECK_INT(parse(&a, 5, space), -EINVAL);

    char req[128];
    CHECK_INT(probe_format_get(req, sizeof(req), "192.168.4.1", "/"),
              (int)strlen("GET / HTTP/1.0\r\nHost: 192.168.4.1\r\nConnection: close\r\n\r\n"));
    CHECK_STR(req, "GET / HTTP/1.0\r\nHost: 192.168.4.1\r\nConnection: close\r\n\r\n");
    char tiny[16];
    CHECK_INT(probe_format_get(tiny, sizeof(tiny), "192.168.4.1", "/"), -EINVAL);
}

static void feed_split(probe_http_t *h, const char *resp, size_t step)
{
    size_t len = strlen(resp);
    for (size_t i = 0; i < len; i += step)
        probe_http_feed(h, resp + i, len - i < step ? len - i : step);
}

static void test_the_response_parser_reads_the_status_line_and_counts_the_body(void)
{
    const char *resp = "HTTP/1.0 200 OK\r\nContent-Length: 5\r\nX: y\r\n\r\nhello";
    for (size_t step = 1; step <= 9; step += 4) {
        probe_http_t h;
        probe_http_init(&h);
        feed_split(&h, resp, step);
        CHECK_INT(h.status, 200);
        CHECK_STR(h.line, "HTTP/1.0 200 OK");
        CHECK_INT((int)h.body, 5);
    }

    probe_http_t bare;
    probe_http_init(&bare);
    feed_split(&bare, "HTTP/1.1 404 Not Found\r\n\r\nabc", 100);
    CHECK_INT(bare.status, 404);
    CHECK_INT((int)bare.body, 3);

    probe_http_t junk;
    probe_http_init(&junk);
    feed_split(&junk, "not http at all\r\n\r\nxx", 100);
    CHECK_INT(junk.status, 0);

    char b[128];
    probe_format_get_result(b, sizeof(b), &bare, 12);
    CHECK_STR(b, "netmem: get status=404 line=HTTP/1.1 404 Not Found body=3 ms=12\r\n");
}

int main(void)
{
    test_an_explicit_peer_leads_the_mode_and_no_peer_keeps_the_old_wait();
    test_a_malformed_peer_is_refused();
    test_an_address_is_ready_when_the_station_interface_holds_a_non_zero_one();
    test_get_mode_parses_and_builds_its_request();
    test_the_response_parser_reads_the_status_line_and_counts_the_body();
    test_sockets();
    test_sink();
    test_source_and_conns();
    test_no_mode_is_refused();
    test_the_memory_line_is_parsable();
    test_the_rate_line();
    return t_report("test_netmem_probe");
}
