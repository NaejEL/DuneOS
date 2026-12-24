/*
 * tests/host/test_free_fmt.c — `free`'s table, flags and /proc/meminfo reader, from the
 * shipped apps/system/bin/free/free_fmt.c.
 */

#include <stdio.h>
#include <string.h>

#include "free_fmt.h"
#include "tassert.h"

#define MAX_LINES 6

static char g_lines[MAX_LINES][160];
static int  g_iserr[MAX_LINES];
static int  g_n;

static void say(const char *line, int is_error, void *ctx)
{
    (void)ctx;
    if (g_n < MAX_LINES) {
        g_iserr[g_n] = is_error;
        snprintf(g_lines[g_n++], sizeof g_lines[0], "%s", line);
    }
}

static const free_mem_t MEM = { .total = 300ull * 1024, .free = 100ull * 1024 };

static int run(int argc, ...)
{
    char *argv[6] = { (char *)"free" };
    __builtin_va_list ap;
    __builtin_va_start(ap, argc);
    for (int i = 1; i < argc; i++) argv[i] = __builtin_va_arg(ap, char *);
    __builtin_va_end(ap);
    g_n = 0;
    return free_run(argc, argv, &MEM, say, NULL);
}

static void test_default_is_kib(void)
{
    CHECK_INT(run(1), FREE_EXIT_OK);
    CHECK_INT(g_n, 3);
    CHECK_STR(g_lines[0], "              total        used        free      shared  buff/cache   available");
    CHECK_STR(g_lines[1], "Mem:            300         200         100           0           0         100");
    CHECK_STR(g_lines[2], "Swap:             0           0           0");
    CHECK_INT(g_iserr[0] | g_iserr[1] | g_iserr[2], 0);

    CHECK_INT(run(2, "-k"), FREE_EXIT_OK);
    CHECK_STR(g_lines[1], "Mem:            300         200         100           0           0         100");
}

static void test_units(void)
{
    CHECK_INT(run(2, "-b"), FREE_EXIT_OK);
    CHECK_STR(g_lines[1], "Mem:         307200      204800      102400           0           0      102400");

    free_mem_t big = { .total = 5ull * 1024 * 1024, .free = 2ull * 1024 * 1024 };
    char *m[] = { (char *)"free", (char *)"-m" };
    g_n = 0;
    CHECK_INT(free_run(2, m, &big, say, NULL), FREE_EXIT_OK);
    CHECK_STR(g_lines[1], "Mem:              5           3           2           0           0           2");

    CHECK_INT(run(2, "-h"), FREE_EXIT_OK);
    CHECK_STR(g_lines[1], "Mem:          300Ki       200Ki       100Ki          0B          0B       100Ki");
    CHECK_STR(g_lines[2], "Swap:            0B          0B          0B");

    free_mem_t small = { .total = 1536, .free = 512 };
    char *h[] = { (char *)"free", (char *)"-h" };
    g_n = 0;
    CHECK_INT(free_run(2, h, &small, say, NULL), FREE_EXIT_OK);
    CHECK_STR(g_lines[1], "Mem:          1.5Ki       1.0Ki        512B          0B          0B        512B");
}

static void test_refusals(void)
{
    CHECK_INT(run(2, "-x"), FREE_EXIT_USAGE);
    CHECK_INT(g_n, 2);
    CHECK_STR(g_lines[0], "free: invalid option -- 'x'");
    CHECK_STR(g_lines[1], FREE_USAGE);
    CHECK_INT(g_iserr[0] & g_iserr[1], 1);

    CHECK_INT(run(2, "now"), FREE_EXIT_USAGE);
    CHECK_INT(FREE_EXIT_USAGE, 1);
}

static void test_meminfo_parser(void)
{
    free_mem_t m;
    const char *internal =
        "MemTotal:          300 kB\nMemFree:           100 kB\nMemAvailable:      100 kB\n"
        "MemLargest:         64 kB\nExecFree:           20 kB\n";
    CHECK_INT(free_parse_meminfo(internal, &m), 0);
    CHECK_INT(m.total, 300 * 1024);
    CHECK_INT(m.free, 100 * 1024);

    const char *psram =
        "MemTotal:          300 kB\nMemFree:           100 kB\nExtTotal:         8192 kB\nExtFree:          4096 kB\n";
    CHECK_INT(free_parse_meminfo(psram, &m), 0);
    CHECK_INT(m.total, (300 + 8192) * 1024);
    CHECK_INT(m.free, (100 + 4096) * 1024);

    CHECK_INT(free_parse_meminfo("MemTotal: 3 kB\n", &m), -1);
    CHECK_INT(free_parse_meminfo("", &m), -1);
    CHECK_INT(free_parse_meminfo("MemTotal: x kB\nMemFree: 1 kB\n", &m), -1);
}

int main(void)
{
    test_default_is_kib();
    test_units();
    test_refusals();
    test_meminfo_parser();
    return t_report("test_free_fmt");
}
