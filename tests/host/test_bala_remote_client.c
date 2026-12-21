/*
 * apps/user/test_bala_remote/tbr_core.c as shipped: the argument parser, the request URL
 * of each pattern and the latency statistics, plus the closing zero command.
 */
#include <errno.h>
#include <string.h>

#include "tbr_core.h"
#include "tassert.h"

static int parse(tbr_args_t *a, const char *line)
{
    static char buf[256];
    static char *argv[24];
    snprintf(buf, sizeof(buf), "%s", line);
    int argc = 0;
    argv[argc++] = "test_bala_remote";
    for (char *p = strtok(buf, " "); p && argc < 24; p = strtok(NULL, " ")) argv[argc++] = p;
    return tbr_parse_args(argc, argv, a);
}

static void test_args(void)
{
    tbr_args_t a;
    CHECK_INT(parse(&a, "--host 192.168.1.20 --token ABCD2345"), 0);
    CHECK_INT(a.port, 80);
    CHECK_INT(a.rate, 10);
    CHECK_INT(a.pattern, TBR_STATUS);
    CHECK_STR(a.host, "192.168.1.20");

    CHECK_INT(parse(&a, "--host 10.0.0.1 --port 8080 --token Zz9 --rate 20 --seconds 60 --pattern drive"), 0);
    CHECK_INT(a.port, 8080);
    CHECK_INT(a.rate, 20);
    CHECK_INT(a.seconds, 60);
    CHECK_INT(a.pattern, TBR_DRIVE);

    static const char *const bad[] = {
        "--token ABCD2345", "--host 10.0.0.1", "--host 10.0.0.1 --token",
        "--host example.com --token A", "--host 10.0.0 --token A", "--host 10.0.0.1.2 --token A",
        "--host 10.0.0.1 --token A --port 0", "--host 10.0.0.1 --token A --port 70000",
        "--host 10.0.0.1 --token A --rate 0", "--host 10.0.0.1 --token A --rate 21",
        "--host 10.0.0.1 --token A --seconds 0", "--host 10.0.0.1 --token A --seconds 3601",
        "--host 10.0.0.1 --token A --pattern fly", "--host 10.0.0.1 --token A --token B",
        "--host 10.0.0.1 --token A --bogus 1", "--host 10.0.0.1 --token a-b",
        "--host 10.0.0.1 --token A --rate x",
    };
    for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) CHECK_INT(parse(&a, bad[i]), -EINVAL);
}

static void test_urls(void)
{
    tbr_args_t a;
    char u[192];
    CHECK_INT(parse(&a, "--host 10.0.0.1 --port 8080 --token ABCD2345"), 0);
    CHECK(tbr_url(&a, 0, 10, u, sizeof(u)) > 0);
    CHECK_STR(u, "http://10.0.0.1:8080/s?k=ABCD2345&c=tbrA");
    CHECK_INT(tbr_stop_url(&a, 5, u, sizeof(u)), 0);

    CHECK_INT(parse(&a, "--host 10.0.0.1 --token ABCD2345 --pattern drive"), 0);
    CHECK(tbr_url(&a, 0, 10, u, sizeof(u)) > 0);
    CHECK_STR(u, "http://10.0.0.1:80/c?k=ABCD2345&s=0.3&t=0.3&q=1&c=tbrA");
    CHECK(tbr_url(&a, 9, 10, u, sizeof(u)) > 0);
    CHECK(strstr(u, "s=0.3&t=0.3&q=10") != NULL);
    CHECK(tbr_url(&a, 10, 10, u, sizeof(u)) > 0);
    CHECK(strstr(u, "s=-0.3&t=-0.3&q=11") != NULL);
    CHECK(tbr_url(&a, 20, 10, u, sizeof(u)) > 0);
    CHECK(strstr(u, "s=0.3&t=0.3") != NULL);
    CHECK(tbr_stop_url(&a, 30, u, sizeof(u)) > 0);
    CHECK_STR(u, "http://10.0.0.1:80/c?k=ABCD2345&s=0&t=0&q=31&c=tbrA");

    CHECK_INT(parse(&a, "--host 10.0.0.1 --token ABCD2345 --pattern badtoken"), 0);
    CHECK(tbr_url(&a, 0, 10, u, sizeof(u)) > 0);
    CHECK(strstr(u, "k=ZBCD2345") != NULL);
    CHECK_INT(tbr_stop_url(&a, 1, u, sizeof(u)), 0);

    CHECK_INT(parse(&a, "--host 10.0.0.1 --token ABCD2345 --pattern second"), 0);
    CHECK(tbr_url(&a, 0, 10, u, sizeof(u)) > 0);
    CHECK(strstr(u, "c=tbrB") != NULL);

    CHECK_INT(tbr_url(&a, 0, 10, u, 20), -E2BIG);
}

static void test_stats(void)
{
    tbr_stats_t s;
    char line[160];
    tbr_stats_init(&s);
    CHECK_INT(tbr_stats_pct(&s, 95), 0);
    for (int i = 1; i <= 100; i++) tbr_stats_add(&s, 200, (uint32_t)i);
    tbr_stats_add(&s, 0, 0);
    tbr_stats_add(&s, 403, 5);
    tbr_stats_add(&s, 409, 5);
    tbr_stats_add(&s, 429, 5);
    CHECK_INT(s.err, 1);
    CHECK_INT(s.s200, 100);
    CHECK_INT(s.s403, 1);
    CHECK_INT(s.ok, 103);
    CHECK_INT(tbr_stats_pct(&s, 50), 49);
    CHECK_INT(tbr_stats_pct(&s, 95), 95);
    CHECK_INT(s.max_ms, 100);
    CHECK(tbr_stats_line(&s, line, sizeof(line)) > 0);
    CHECK_STR(line, "ok=103 err=1 s200=100 s403=1 s409=1 s429=1 lat_ms p50=49 p95=95 max=100");

    tbr_stats_init(&s);
    tbr_stats_add(&s, 200, 10);
    tbr_stats_add(&s, 200, 5000);
    CHECK_INT(tbr_stats_pct(&s, 95), 5000);
    CHECK_INT(s.max_ms, 5000);
    CHECK_INT(tbr_stats_line(&s, line, 10), -E2BIG);
}

int main(void)
{
    test_args();
    test_urls();
    test_stats();
    return t_report("test_bala_remote_client");
}
