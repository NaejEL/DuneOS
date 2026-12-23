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
    CHECK_INT(a.chunk, PROBE_SEND_CHUNK);

    char *cmp[] = { "test_netmem", "source", "192.168.4.2", "5601", "30", "1024" };
    CHECK_INT(parse(&a, 6, cmp), 0);
    CHECK_INT(a.chunk, 1024);
    char *zero[] = { "test_netmem", "source", "192.168.4.2", "5601", "30", "0" };
    CHECK_INT(parse(&a, 6, zero), -EINVAL);
    char *big[] = { "test_netmem", "source", "192.168.4.2", "5601", "30", "2881" };
    CHECK_INT(parse(&a, 6, big), -EINVAL);
    char *junk[] = { "test_netmem", "source", "192.168.4.2", "5601", "30", "x" };
    CHECK_INT(parse(&a, 6, junk), -EINVAL);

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

typedef struct {
    int      opened, closed, connect_fails, wait_rc, send_rc, stop_after_ms, wait_calls;
    uint32_t now, step_per_wait, step_per_send;
    uint64_t sent;
} fake_io_t;

static int f_open(void *c)
{
    fake_io_t *f = c;
    if (f->connect_fails) return -1;
    f->opened++;
    return 7;
}
static int f_wait(void *c, int fd, uint32_t ms)
{
    fake_io_t *f = c;
    (void)fd;
    f->wait_calls++;
    f->now += f->step_per_wait ? f->step_per_wait : ms;
    return f->wait_rc;
}
static long f_send(void *c, int fd, const void *b, size_t n)
{
    fake_io_t *f = c;
    (void)fd; (void)b;
    f->now += f->step_per_send;
    if (f->send_rc < 0) return f->send_rc;
    f->sent += n;
    return (long)n;
}
static void f_close(void *c, int fd)
{
    fake_io_t *f = c;
    CHECK_INT(fd, 7);
    f->closed++;
}
static uint32_t f_now(void *c) { return ((fake_io_t *)c)->now; }
static int f_stopped(void *c)
{
    fake_io_t *f = c;
    return f->stop_after_ms && f->now >= (uint32_t)f->stop_after_ms;
}

static probe_io_t io_of(fake_io_t *f)
{
    probe_io_t io = { f_open, f_wait, f_send, f_close, f_now, f_stopped, NULL, f };
    return io;
}

static void test_the_source_closes_its_descriptor_on_every_exit_path(void)
{
    char chunk[8] = "xxxxxxx";
    probe_source_result_t r;

    fake_io_t normal = { .wait_rc = 1, .step_per_send = 100, .now = 0 };
    probe_io_t io = io_of(&normal);
    CHECK_INT(probe_source_run(&io, 2, chunk, sizeof(chunk), &r), 0);
    CHECK_INT(normal.opened, 1);
    CHECK_INT(normal.closed, 1);
    CHECK(r.total > 0 && r.ms >= 2000);

    fake_io_t stalled = { .wait_rc = 0 };
    io = io_of(&stalled);
    CHECK_INT(probe_source_run(&io, 30, chunk, sizeof(chunk), &r), 0);
    CHECK_INT(stalled.opened, 1);
    CHECK_INT(stalled.closed, 1);
    CHECK_INT(r.total, 0);
    CHECK(stalled.wait_calls <= 31);
    CHECK(r.ms >= 30000);

    fake_io_t failing = { .wait_rc = 1, .send_rc = -1 };
    io = io_of(&failing);
    CHECK_INT(probe_source_run(&io, 30, chunk, sizeof(chunk), &r), 0);
    CHECK_INT(failing.opened, 1);
    CHECK_INT(failing.closed, 1);

    fake_io_t broken_wait = { .wait_rc = -1 };
    io = io_of(&broken_wait);
    CHECK_INT(probe_source_run(&io, 30, chunk, sizeof(chunk), &r), 0);
    CHECK_INT(broken_wait.closed, 1);

    fake_io_t stopped = { .wait_rc = 1, .step_per_wait = 10, .step_per_send = 50, .stop_after_ms = 500 };
    io = io_of(&stopped);
    CHECK_INT(probe_source_run(&io, 30, chunk, sizeof(chunk), &r), 0);
    CHECK_INT(stopped.closed, 1);
    CHECK(r.ms < 1000);

    fake_io_t refused = { .connect_fails = 1 };
    io = io_of(&refused);
    CHECK_INT(probe_source_run(&io, 30, chunk, sizeof(chunk), &r), -ECONNREFUSED);
    CHECK_INT(refused.opened, 0);
    CHECK_INT(refused.closed, 0);
}

/* A TCP socket as lwIP presents it with a 2880 B send buffer: writable only once
 * every byte is acknowledged (the low-water mark is SND_BUF - 1), each ACK taking
 * one delayed-ACK interval. */
typedef struct {
    size_t   level;
    uint32_t now;
    int      waits;
} lowwater_t;

#define LW_SNDBUF 2880u
#define LW_ACK_MS 125u

static int lw_open(void *c) { (void)c; return 7; }
static int lw_wait(void *c, int fd, uint32_t ms)
{
    lowwater_t *s = c;
    (void)fd; (void)ms;
    s->waits++;
    s->now += LW_ACK_MS;
    s->level = 0;
    return 1;
}
static long lw_send(void *c, int fd, const void *b, size_t n)
{
    lowwater_t *s = c;
    (void)fd; (void)b;
    size_t room = LW_SNDBUF - s->level;
    size_t take = n < room ? n : room;
    s->level += take;
    return (long)take;
}
static void lw_close(void *c, int fd) { (void)c; (void)fd; }
static uint32_t lw_now(void *c) { return ((lowwater_t *)c)->now; }
static int lw_stopped(void *c) { (void)c; return 0; }

static void test_one_wake_fills_the_whole_send_buffer(void)
{
    char chunk[1024];
    memset(chunk, 'x', sizeof(chunk));
    lowwater_t s = { 0, 0, 0 };
    probe_io_t io = { lw_open, lw_wait, lw_send, lw_close, lw_now, lw_stopped, NULL, &s };
    probe_source_result_t r;

    CHECK_INT(probe_source_run(&io, 1, chunk, sizeof(chunk), &r), 0);

    CHECK_INT(s.waits, 8);
    CHECK_INT(r.total, 7 * LW_SNDBUF);
}

/* The same socket with its segments: the first send of a cycle leaves at once, later
 * bytes queue behind it (Nagle) into segments of up to one MSS. The peer follows lwIP's
 * tcp_ack: it acknowledges every second segment at once, whatever its size, and an odd
 * segment left over waits for the delayed-ACK timer. The figures this model gives are
 * model output, a check of the arithmetic of the chunk size, not a board measurement. */
#define SEG_MSS      1440u
#define SEG_FAST_MS  5u
#define SEG_DELAY_MS 125u

typedef struct {
    uint32_t seg[8];
    int      nseg;
    size_t   level;
    uint32_t now;
    int      delayed_cycles, fast_cycles;
} segmodel_t;

static void seg_add(segmodel_t *s, size_t n)
{
    if (s->nseg >= 2 && s->seg[s->nseg - 1] < SEG_MSS) {
        size_t fit = SEG_MSS - s->seg[s->nseg - 1];
        size_t put = n < fit ? n : fit;
        s->seg[s->nseg - 1] += (uint32_t)put;
        n -= put;
    }
    while (n > 0 && s->nseg < 8) {
        size_t put = n < SEG_MSS ? n : SEG_MSS;
        s->seg[s->nseg++] = (uint32_t)put;
        n -= put;
    }
}

static int sg_wait(void *c, int fd, uint32_t ms)
{
    segmodel_t *s = c;
    (void)fd; (void)ms;
    int whole = s->nseg > 0 && s->nseg % 2 == 0;
    s->now += whole ? SEG_FAST_MS : SEG_DELAY_MS;
    if (s->nseg > 0) { if (whole) s->fast_cycles++; else s->delayed_cycles++; }
    s->nseg = 0;
    s->level = 0;
    return 1;
}

static uint32_t sg_now(void *c) { return ((segmodel_t *)c)->now; }

static long sg_send(void *c, int fd, const void *b, size_t n)
{
    segmodel_t *s = c;
    (void)fd; (void)b;
    size_t room = LW_SNDBUF - s->level;
    size_t take = n < room ? n : room;
    if (take == 0) return 0;
    s->level += take;
    seg_add(s, take);
    return (long)take;
}

static uint64_t run_segmodel(size_t chunk_len, segmodel_t *s, probe_source_result_t *r)
{
    char chunk[PROBE_SEND_CHUNK];
    memset(chunk, 'x', sizeof(chunk));
    probe_io_t io = { lw_open, sg_wait, sg_send, lw_close, sg_now, lw_stopped, NULL, s };
    CHECK_INT(probe_source_run(&io, 1, chunk, chunk_len, r), 0);
    return r->total;
}

static void test_a_wake_sends_whole_segments_so_the_peer_acknowledges_at_once(void)
{
    segmodel_t odd = { .nseg = 0 };
    probe_source_result_t ro;
    run_segmodel(1024, &odd, &ro);
    CHECK(odd.delayed_cycles > 0);
    CHECK(ro.total < 10 * LW_SNDBUF);

    segmodel_t whole = { .nseg = 0 };
    probe_source_result_t rw;
    run_segmodel(PROBE_SEND_CHUNK, &whole, &rw);
    CHECK_INT(whole.delayed_cycles, 0);
    CHECK(whole.fast_cycles > 100);
    CHECK(rw.total >= 63u * 1000u); /* the model's figure, not the board's */
    CHECK(rw.eagain + 1 >= rw.wakes && rw.eagain <= rw.wakes);
    CHECK_INT(rw.shorts, 0);
    CHECK(rw.sends + 1 >= rw.wakes && rw.sends <= rw.wakes);
    CHECK(rw.total > 10 * ro.total);
}

static void test_the_source_stats_line_is_parsable(void)
{
    probe_source_result_t r = { .total = 5760, .ms = 2000, .wakes = 2, .sends = 2, .eagain = 2,
                                .shorts = 1 };
    char b[128];
    probe_format_source_stats(b, sizeof(b), &r, 2880);
    CHECK_STR(b, "netmem: source-stats chunk=2880 wakes=2 sends=2 eagain=2 short=1 bytes_per_wake=2880 wakes_per_s=1\r\n");
    probe_source_result_t z;
    memset(&z, 0, sizeof(z));
    probe_format_source_stats(b, sizeof(b), &z, 1024);
    CHECK_STR(b, "netmem: source-stats chunk=1024 wakes=0 sends=0 eagain=0 short=0 bytes_per_wake=0 wakes_per_s=0\r\n");
}

static void test_logs_mode_parses_within_the_klog_rate_budget(void)
{
    probe_args_t a;
    char *ok[] = { "test_netmem", "logs", "600", "60" };
    CHECK_INT(probe_parse(4, ok, &a), 0);
    CHECK_INT(a.mode, PROBE_LOGS);
    CHECK_INT(a.count, 600);
    CHECK_INT(a.interval_ms, 60);

    char *fast[] = { "test_netmem", "logs", "10", "54" };
    CHECK_INT(probe_parse(4, fast, &a), -EINVAL);
    char *none[] = { "test_netmem", "logs", "0", "60" };
    CHECK_INT(probe_parse(4, none, &a), -EINVAL);
    char *many[] = { "test_netmem", "logs", "1001", "60" };
    CHECK_INT(probe_parse(4, many, &a), -EINVAL);
    char *short_args[] = { "test_netmem", "logs", "10" };
    CHECK_INT(probe_parse(3, short_args, &a), -EINVAL);
}

int main(void)
{
    test_logs_mode_parses_within_the_klog_rate_budget();
    test_a_wake_sends_whole_segments_so_the_peer_acknowledges_at_once();
    test_the_source_stats_line_is_parsable();
    test_one_wake_fills_the_whole_send_buffer();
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
    test_the_source_closes_its_descriptor_on_every_exit_path();
    return t_report("test_netmem_probe");
}
