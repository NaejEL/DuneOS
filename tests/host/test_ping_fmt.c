#include "tassert.h"
#include "ping_fmt.h"

int main(void)
{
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
