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

int main(void)
{
    test_sockets();
    test_sink();
    test_source_and_conns();
    test_no_mode_is_refused();
    test_the_memory_line_is_parsable();
    test_the_rate_line();
    return t_report("test_netmem_probe");
}
