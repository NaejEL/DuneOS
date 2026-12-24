/*
 * NET-RAM-01: the probe app's pure unit (argument parsing, report line formats),
 * compiled as shipped.
 */
#include <errno.h>
#include <stdio.h>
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
static long f_send(void *c, int fd, const void *b, size_t n, int block)
{
    fake_io_t *f = c;
    (void)fd; (void)b; (void)block;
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
    CHECK_INT(probe_source_run(&io, 2, chunk, sizeof(chunk), PROBE_SEND_FILL, &r), 0);
    CHECK_INT(normal.opened, 1);
    CHECK_INT(normal.closed, 1);
    CHECK(r.total > 0 && r.ms >= 2000);

    fake_io_t stalled = { .wait_rc = 0 };
    io = io_of(&stalled);
    CHECK_INT(probe_source_run(&io, 30, chunk, sizeof(chunk), PROBE_SEND_FILL, &r), 0);
    CHECK_INT(stalled.opened, 1);
    CHECK_INT(stalled.closed, 1);
    CHECK_INT(r.total, 0);
    CHECK(stalled.wait_calls <= 31);
    CHECK(r.ms >= 30000);

    fake_io_t failing = { .wait_rc = 1, .send_rc = -1 };
    io = io_of(&failing);
    CHECK_INT(probe_source_run(&io, 30, chunk, sizeof(chunk), PROBE_SEND_FILL, &r), 0);
    CHECK_INT(failing.opened, 1);
    CHECK_INT(failing.closed, 1);

    fake_io_t broken_wait = { .wait_rc = -1 };
    io = io_of(&broken_wait);
    CHECK_INT(probe_source_run(&io, 30, chunk, sizeof(chunk), PROBE_SEND_FILL, &r), 0);
    CHECK_INT(broken_wait.closed, 1);

    fake_io_t stopped = { .wait_rc = 1, .step_per_wait = 10, .step_per_send = 50, .stop_after_ms = 500 };
    io = io_of(&stopped);
    CHECK_INT(probe_source_run(&io, 30, chunk, sizeof(chunk), PROBE_SEND_FILL, &r), 0);
    CHECK_INT(stopped.closed, 1);
    CHECK(r.ms < 1000);

    fake_io_t refused = { .connect_fails = 1 };
    io = io_of(&refused);
    CHECK_INT(probe_source_run(&io, 30, chunk, sizeof(chunk), PROBE_SEND_FILL, &r), -ECONNREFUSED);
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
static long lw_send(void *c, int fd, const void *b, size_t n, int block)
{
    lowwater_t *s = c;
    (void)fd; (void)b; (void)block;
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

    CHECK_INT(probe_source_run(&io, 1, chunk, sizeof(chunk), PROBE_SEND_FILL, &r), 0);

    CHECK_INT(s.waits, 8);
    CHECK_INT(r.total, 7 * LW_SNDBUF);
}

/* A TCP sender with lwIP's own rules, against a peer that follows lwIP's tcp_ack, over a link
 * of 7 ms one way (calibrated to the 184 kB/s of the bench at 2880 B) at 20 Mb/s:
 *   - tcp_write appends to the last unsent segment up to one MSS, and tcp_output follows each write;
 *   - Nagle (tcp_do_output_nagle) holds a small unsent segment while another is unacknowledged,
 *     unless two segments or a full one are queued or the send buffer is full;
 *   - the peer acknowledges every second segment at once, an odd one at its next 250 ms timer tick;
 *   - a socket is writable while more than `lowat` bytes of the send buffer are free (TCP_SNDLOWAT).
 * The figures it gives are model output, a check of the arithmetic of block sizes and thresholds,
 * not a board measurement. */
#define M_MSS       1440u
#define M_SNDBUF    2880u
#define M_OWD_US    7000u
#define M_TICK_US   250000u
#define M_CALL_US   50u
#define M_MAX_SEGS  16
#define M_MAX_EV    64
#define M_RUN_S     20u            /* long enough to average the phase of the 250 ms tick */

enum { EV_SEG, EV_ACK, EV_TIMER };

typedef struct { uint64_t t; int kind; uint64_t arg; } m_event_t;

typedef struct {
    uint32_t  lowat;
    uint64_t  phase;               /* offset of the receiver's 250 ms tick */
    uint64_t  now;                 /* microseconds */
    uint32_t  unsent[M_MAX_SEGS];
    int       nunsent;
    uint32_t  unacked[M_MAX_SEGS];
    uint64_t  unacked_end[M_MAX_SEGS];
    int       nunacked;
    uint32_t  used;                /* bytes in unsent + unacked */
    uint64_t  sent_end;
    uint64_t  link_free;
    uint64_t  rx_bytes;
    int       rx_delay;
    m_event_t ev[M_MAX_EV];
    int       nev;
    int       dead;                /* the model could not make progress */
} tcpmodel_t;

static void m_schedule(tcpmodel_t *m, uint64_t t, int kind, uint64_t arg)
{
    if (m->nev >= M_MAX_EV && !(m->dead = 1)) { m->dead = 1; return; }
    m->ev[m->nev++] = (m_event_t){ t, kind, arg };
}

static void m_output(tcpmodel_t *m)
{
    if (m->nunsent == 0) return;
    int allowed = m->nunacked == 0 || m->nunsent > 1 || m->unsent[0] >= M_MSS ||
                  m->used >= M_SNDBUF;
    if (!allowed) return;
    for (int i = 0; i < m->nunsent && m->nunacked < M_MAX_SEGS; i++) {
        uint32_t len = m->unsent[i];
        m->sent_end += len;
        m->unacked[m->nunacked] = len;
        m->unacked_end[m->nunacked++] = m->sent_end;
        uint64_t start = m->now > m->link_free ? m->now : m->link_free;
        m->link_free = start + (uint64_t)len * 2 / 5;
        m_schedule(m, m->link_free + M_OWD_US, EV_SEG, len);
    }
    m->nunsent = 0;
}

static uint32_t m_free(const tcpmodel_t *m) { return M_SNDBUF - m->used; }
static int m_writable(const tcpmodel_t *m) { return m_free(m) > m->lowat; }

static void m_event(tcpmodel_t *m, const m_event_t *e)
{
    switch (e->kind) {
    case EV_SEG:
        m->rx_bytes += e->arg;
        if (m->rx_delay) {
            m->rx_delay = 0;
            m_schedule(m, e->t + M_OWD_US, EV_ACK, m->rx_bytes);
        } else {
            m->rx_delay = 1;
            m_schedule(m, ((e->t + m->phase) / M_TICK_US + 1) * M_TICK_US - m->phase, EV_TIMER, 0);
        }
        break;
    case EV_TIMER:
        if (m->rx_delay) {
            m->rx_delay = 0;
            m_schedule(m, e->t + M_OWD_US, EV_ACK, m->rx_bytes);
        }
        break;
    case EV_ACK: {
        int k = 0;
        while (k < m->nunacked && m->unacked_end[k] <= e->arg) { m->used -= m->unacked[k]; k++; }
        memmove(m->unacked, m->unacked + k, (size_t)(m->nunacked - k) * sizeof(m->unacked[0]));
        memmove(m->unacked_end, m->unacked_end + k, (size_t)(m->nunacked - k) * sizeof(m->unacked_end[0]));
        m->nunacked -= k;
        m_output(m);
        break;
    }
    }
}

/* Take the earliest event, moving the clock to it. */
static int m_step(tcpmodel_t *m)
{
    if (m->nev == 0 || m->dead) { m->dead = 1; return 0; }
    int best = 0;
    for (int i = 1; i < m->nev; i++) if (m->ev[i].t < m->ev[best].t) best = i;
    m_event_t e = m->ev[best];
    m->ev[best] = m->ev[--m->nev];
    if (e.t > m->now) m->now = e.t;
    m_event(m, &e);
    return 1;
}

static void m_drain(tcpmodel_t *m)
{
    for (;;) {
        int best = -1;
        for (int i = 0; i < m->nev; i++)
            if (m->ev[i].t <= m->now && (best < 0 || m->ev[i].t < m->ev[best].t)) best = i;
        if (best < 0) return;
        m_event_t e = m->ev[best];
        m->ev[best] = m->ev[--m->nev];
        m_event(m, &e);
    }
}

static size_t m_write(tcpmodel_t *m, size_t n)
{
    m_drain(m);
    size_t take = n < m_free(m) ? n : m_free(m);
    m->now += M_CALL_US;
    if (take == 0) return 0;
    m->used += (uint32_t)take;
    size_t left = take;
    if (m->nunsent > 0 && m->unsent[m->nunsent - 1] < M_MSS) {
        size_t fit = M_MSS - m->unsent[m->nunsent - 1];
        size_t put = left < fit ? left : fit;
        m->unsent[m->nunsent - 1] += (uint32_t)put;
        left -= put;
    }
    while (left > 0 && m->nunsent < M_MAX_SEGS) {
        size_t put = left < M_MSS ? left : M_MSS;
        m->unsent[m->nunsent++] = (uint32_t)put;
        left -= put;
    }
    m_output(m);
    return take;
}

static int m_wait_ready(tcpmodel_t *m)
{
    m_drain(m);
    while (!m_writable(m))
        if (!m_step(m)) return 0;
    return 1;
}

static int m_open(void *c) { (void)c; return 7; }
static void m_close(void *c, int fd) { (void)c; (void)fd; }
static int m_stopped(void *c) { return ((tcpmodel_t *)c)->dead; }
static uint32_t m_now_ms(void *c) { return (uint32_t)(((tcpmodel_t *)c)->now / 1000u); }

static int m_wait(void *c, int fd, uint32_t ms)
{
    (void)fd; (void)ms;
    tcpmodel_t *m = c;
    int ok = m_wait_ready(m);
    m->now += M_CALL_US;
    return ok ? 1 : -1;
}

/* A blocking sender is DuneOS's xfer(): a non-blocking attempt first, which lwIP satisfies with
 * whatever fits (the short part is queued), then a wait for writability once nothing fits. */
static long m_send(void *c, int fd, const void *b, size_t n, int block)
{
    (void)fd; (void)b;
    tcpmodel_t *m = c;
    if (!block) return (long)m_write(m, n);
    size_t left = n;
    while (left > 0) {
        size_t took = m_write(m, left);
        left -= took;
        if (left > 0 && took == 0 && !m_wait_ready(m)) return -1;
    }
    return (long)n;
}

#define M_PHASES 5

/* Source rate in kB/s (1 kB = 1000 B), averaged over five offsets of the receiver's tick: a
 * sender's rate depends on where its round trips fall against the free-running 250 ms timer. */
static uint32_t model_rate(uint32_t lowat, probe_send_t sender, size_t chunk, tcpmodel_t *out)
{
    static char block[PROBE_SEND_CHUNK];
    uint64_t bytes = 0, ms = 0;
    for (int p = 0; p < M_PHASES; p++) {
        tcpmodel_t m;
        memset(&m, 0, sizeof(m));
        m.lowat = lowat;
        m.phase = (uint64_t)p * M_TICK_US / M_PHASES;
        probe_io_t io = { m_open, m_wait, m_send, m_close, m_now_ms, m_stopped, NULL, &m };
        probe_source_result_t r;
        CHECK_INT(probe_source_run(&io, M_RUN_S, block, chunk, sender, &r), 0);
        CHECK(!m.dead);
        bytes += r.total;
        ms += r.ms;
        if (out) *out = m;
    }
    return ms ? (uint32_t)(bytes / ms) : 0;
}

static const probe_send_t MODES[3] = { PROBE_SEND_FILL, PROBE_SEND_BLOCK, PROBE_SEND_ONE };

static void test_the_model_reproduces_the_two_bench_figures(void)
{
    uint32_t full = model_rate(2879, PROBE_SEND_FILL, 2880, NULL);
    uint32_t small = model_rate(2879, PROBE_SEND_FILL, 1024, NULL);
    CHECK(full >= 150 && full <= 200);
    CHECK(small < 25);
    CHECK(full > 6 * small);
}

/* A blocking sender queues the short part of a block lwIP accepts and then waits for the whole
 * buffer to drain (a mark of 2879 is writable only when all 2880 B are free), so its three
 * segments per round leave the 250 ms delayed-ACK parity to chance; it is slow, but not as slow
 * as a sender that writes to the mark. */
static void test_with_lwips_default_mark_a_1024_byte_block_is_slow(void)
{
    CHECK(model_rate(2879, PROBE_SEND_FILL, 1024, NULL) < 25);
    CHECK(model_rate(2879, PROBE_SEND_ONE, 1024, NULL) < 25);
    uint32_t block = model_rate(2879, PROBE_SEND_BLOCK, 1024, NULL);
    printf("lowat 2879, block, 1024 B: %u kB/s\n", (unsigned)block);
    CHECK(block < 60);
}

static void test_a_mark_of_one_mss_leaves_the_one_send_per_wake_sender_slow(void)
{
    CHECK(model_rate(1440, PROBE_SEND_ONE, 1024, NULL) < 25);
}

static void test_with_a_mark_of_zero_no_block_size_is_slow_in_any_mode(void)
{
    for (int i = 0; i < 3; i++) {
        uint32_t ref = model_rate(0, MODES[i], 2880, NULL);
        CHECK(ref >= 150);
        for (size_t chunk = 128; chunk <= 2880; chunk += 32) {
            uint32_t rate = model_rate(0, MODES[i], chunk, NULL);
            if (rate * 100 < ref * 60) {
                printf("lowat 0, %s, chunk %zu: %u kB/s of %u\n", probe_send_name(MODES[i]),
                       chunk, (unsigned)rate, (unsigned)ref);
                CHECK(0);
            }
        }
    }
}

static void test_the_modes_name_themselves_and_the_model_counts_what_they_do(void)
{
    tcpmodel_t m;
    uint32_t r = model_rate(0, PROBE_SEND_ONE, 1024, &m);
    CHECK(r >= 150);
    CHECK_STR(probe_send_name(PROBE_SEND_BLOCK), "block");
    CHECK_STR(probe_send_name((probe_send_t)9), "?");
}

static void test_the_source_stats_line_is_parsable(void)
{
    probe_source_result_t r = { .total = 5760, .ms = 2000, .wakes = 2, .sends = 2, .eagain = 2,
                                .shorts = 1 };
    char b[160];
    probe_format_source_stats(b, sizeof(b), &r, 2880);
    CHECK_STR(b, "netmem: source-stats chunk=2880 mode=fill wakes=2 sends=2 eagain=2 short=1 bytes_per_wake=2880 wakes_per_s=1\r\n");
    probe_source_result_t z;
    memset(&z, 0, sizeof(z));
    probe_format_source_stats(b, sizeof(b), &z, 1024);
    CHECK_STR(b, "netmem: source-stats chunk=1024 mode=fill wakes=0 sends=0 eagain=0 short=0 bytes_per_wake=0 wakes_per_s=0\r\n");
    r.sender = PROBE_SEND_BLOCK;
    probe_format_source_stats(b, sizeof(b), &r, 512);
    CHECK(strstr(b, "chunk=512 mode=block wakes=2 ") != NULL);
    r.sender = PROBE_SEND_ONE;
    probe_format_source_stats(b, sizeof(b), &r, 512);
    CHECK(strstr(b, "chunk=512 mode=one wakes=2 ") != NULL);
}

static void test_source_takes_a_sender_mode_after_the_chunk(void)
{
    probe_args_t a;
    char *plain[] = { "test_netmem", "source", "192.168.4.2", "5601", "30" };
    CHECK_INT(parse(&a, 5, plain), 0);
    CHECK_INT(a.sender, PROBE_SEND_FILL);
    char *chunk[] = { "test_netmem", "source", "192.168.4.2", "5601", "30", "1024" };
    CHECK_INT(parse(&a, 6, chunk), 0);
    CHECK_INT(a.sender, PROBE_SEND_FILL);
    CHECK_INT(a.chunk, 1024);

    char *fill[] = { "test_netmem", "source", "192.168.4.2", "5601", "30", "1024", "fill" };
    CHECK_INT(parse(&a, 7, fill), 0);
    CHECK_INT(a.sender, PROBE_SEND_FILL);
    char *block[] = { "test_netmem", "source", "192.168.4.2", "5601", "30", "512", "block" };
    CHECK_INT(parse(&a, 7, block), 0);
    CHECK_INT(a.sender, PROBE_SEND_BLOCK);
    CHECK_INT(a.chunk, 512);
    char *one[] = { "test_netmem", "--peer", "192.168.4.1", "source", "192.168.4.1", "5601", "15", "1440", "one" };
    CHECK_INT(parse(&a, 9, one), 0);
    CHECK_INT(a.sender, PROBE_SEND_ONE);
    CHECK_INT(a.mode, PROBE_SOURCE);

    char *other[] = { "test_netmem", "source", "192.168.4.2", "5601", "30", "1024", "nagle" };
    CHECK_INT(parse(&a, 7, other), -EINVAL);
    char *upper[] = { "test_netmem", "source", "192.168.4.2", "5601", "30", "1024", "FILL" };
    CHECK_INT(parse(&a, 7, upper), -EINVAL);
    char *early[] = { "test_netmem", "source", "192.168.4.2", "5601", "30", "block" };
    CHECK_INT(parse(&a, 6, early), -EINVAL);
    char *extra[] = { "test_netmem", "source", "192.168.4.2", "5601", "30", "1024", "one", "x" };
    CHECK_INT(parse(&a, 8, extra), -EINVAL);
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
    test_source_takes_a_sender_mode_after_the_chunk();
    test_the_model_reproduces_the_two_bench_figures();
    test_with_lwips_default_mark_a_1024_byte_block_is_slow();
    test_a_mark_of_one_mss_leaves_the_one_send_per_wake_sender_slow();
    test_with_a_mark_of_zero_no_block_size_is_slow_in_any_mode();
    test_the_modes_name_themselves_and_the_model_counts_what_they_do();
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
