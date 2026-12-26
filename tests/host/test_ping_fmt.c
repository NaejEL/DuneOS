#include "tassert.h"
#include "ping_fmt.h"

#include <stdio.h>
#include <string.h>

static char g_lines[16][160];
static int  g_nl, g_sends, g_rests;
static int  g_lose_seq = -1;
static int  g_stop_seq = -1;     /* SIGINT arrives while this request waits */
static int  g_stop_rest = -1;    /* ... or while the interval after this one runs out */

static int f_send(void *ctx, int seq) { (void)ctx; (void)seq; g_sends++; return 0; }
static int f_wait(void *ctx, int seq, int wait_s, ping_reply_t *r)
{
    (void)ctx;
    CHECK_INT(wait_s, 1);
    if (seq == g_stop_seq) return -2;
    if (seq == g_lose_seq) return 0;
    r->bytes = 64;
    snprintf(r->ip, sizeof r->ip, "10.0.0.1");
    r->ttl = 64;
    r->rtt_us = 1500 + seq;
    return 1;
}
static int f_rest(void *ctx) { (void)ctx; return g_rests++ == g_stop_rest; }
static void f_line(void *ctx, const char *t) { (void)ctx; snprintf(g_lines[g_nl++], 160, "%s", t); }

static void test_run(void)
{
    const ping_env_t env = { NULL, f_send, f_wait, f_rest, f_line };
    ping_args_t a = { .count = 2, .wait_s = 1 };
    ping_stats_t st = { 0 };
    CHECK_INT(ping_run(&a, &env, &st), 0);
    CHECK_INT(g_sends, 2);
    CHECK_INT(st.sent, 2);
    CHECK_INT(st.received, 2);
    CHECK_INT(g_nl, 2);
    CHECK_INT(g_rests, 1);
    CHECK_STR(g_lines[0], "64 bytes from 10.0.0.1: seq=0 ttl=64 time=1.500 ms");
    CHECK_STR(g_lines[1], "64 bytes from 10.0.0.1: seq=1 ttl=64 time=1.501 ms");

    g_nl = g_sends = g_rests = 0;
    g_lose_seq = 1;
    memset(&st, 0, sizeof st);
    CHECK_INT(ping_run(&a, &env, &st), 0);
    CHECK_INT(st.sent, 2);
    CHECK_INT(st.received, 1);
    CHECK_INT(g_nl, 1);

    g_nl = g_sends = 0;
    g_lose_seq = -1;
    a.quiet = 1;
    memset(&st, 0, sizeof st);
    ping_run(&a, &env, &st);
    CHECK_INT(g_nl, 0);
    CHECK_INT(st.received, 2);
}

/* Ctrl-C ends the loop with a success status and leaves the counts the statistics print. */
static void test_interrupted(void)
{
    const ping_env_t env = { NULL, f_send, f_wait, f_rest, f_line };
    ping_args_t a = { .count = 0, .wait_s = 1 };
    ping_stats_t st = { 0 };
    char lines[2][128];

    g_nl = g_sends = g_rests = 0;
    g_lose_seq = -1;
    g_stop_seq = 2;
    CHECK_INT(ping_run(&a, &env, &st), 0);
    CHECK_INT(st.sent, 3);
    CHECK_INT(st.received, 2);
    CHECK(ping_fmt_stats(&st, lines) > 0);
    CHECK(strstr(lines[0], "3 packets transmitted, 2 packets received") != NULL);

    g_nl = g_sends = g_rests = 0;
    g_stop_seq = -1;
    g_stop_rest = 1;
    memset(&st, 0, sizeof st);
    CHECK_INT(ping_run(&a, &env, &st), 0);
    CHECK_INT(st.sent, 2);
    CHECK_INT(st.received, 2);
    g_stop_rest = -1;
}

int main(void)
{
    test_run();
    test_interrupted();
    char bl[64];
    ping_fmt_bad_address("x", bl, sizeof bl);
    CHECK_STR(bl, "ping: bad address 'x'");

    ping_args_t a;
    const char *bad;

    char *p0[] = { "ping", "example.org" };
    CHECK_INT(ping_parse(2, p0, &a, &bad), 0);
    CHECK_STR(a.host, "example.org");
    CHECK(a.count == 0 && a.wait_s == 1 && !a.quiet);

    char *p1[] = { "ping", "-c", "3", "-W", "2", "-q", "10.0.0.1" };
    CHECK_INT(ping_parse(7, p1, &a, &bad), 0);
    CHECK(a.count == 3 && a.wait_s == 2 && a.quiet);
    CHECK_STR(a.host, "10.0.0.1");

    char *p2[] = { "ping", "-c2", "h" };
    CHECK_INT(ping_parse(3, p2, &a, &bad), 0);
    CHECK_INT(a.count, 2);

    char *extra[] = { "ping", "host", "3" };
    CHECK_INT(ping_parse(3, extra, &a, &bad), '-');
    CHECK_STR(bad, "3");

    char *nohost[] = { "ping", "-q" };
    CHECK_INT(ping_parse(2, nohost, &a, &bad), '-');

    char *badc[] = { "ping", "-c", "0", "h" };
    CHECK_INT(ping_parse(4, badc, &a, &bad), 'c');
    char *badw[] = { "ping", "-W", "x", "h" };
    CHECK_INT(ping_parse(4, badw, &a, &bad), 'W');
    char *flag[] = { "ping", "-z", "h" };
    CHECK_INT(ping_parse(3, flag, &a, &bad), 'z');
    CHECK(bad == NULL);

    char line[128];
    ping_fmt_header("example.org", "93.184.216.34", line, sizeof line);
    CHECK_STR(line, "PING example.org (93.184.216.34): 56 data bytes");
    ping_fmt_reply(64, "93.184.216.34", 0, 57, 12345, line, sizeof line);
    CHECK_STR(line, "64 bytes from 93.184.216.34: seq=0 ttl=57 time=12.345 ms");
    ping_fmt_reply(64, "10.0.0.1", 4, 64, 7, line, sizeof line);
    CHECK_STR(line, "64 bytes from 10.0.0.1: seq=4 ttl=64 time=0.007 ms");

    ping_stats_t s = { .sent = 4 };
    char out[2][128];
    CHECK_INT(ping_fmt_stats(&s, out), 1);
    CHECK_STR(out[0], "4 packets transmitted, 0 packets received, 100% packet loss");
    ping_stats_add(&s, 10000);
    ping_stats_add(&s, 20000);
    ping_stats_add(&s, 30000);
    CHECK_INT(ping_fmt_stats(&s, out), 2);
    CHECK_STR(out[0], "4 packets transmitted, 3 packets received, 25% packet loss");
    CHECK_STR(out[1], "round-trip min/avg/max = 10.000/20.000/30.000 ms");

    return t_report("test_ping_fmt");
}
