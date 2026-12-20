/*
 * The calibration build's lwipstats file, as shipped (lwipstats.c compiled for the file path):
 * with ESP-IDF's lwIP the counters were absent and the file read back as spaces; with them the
 * file holds memp rows and the mem line after lwipstats_create() and one refresh.
 */
#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>

#include "lwipstats.h"
#include "tassert.h"

static int g_have_counters;
static unsigned g_used;

int hal_lwip_stats(hal_lwip_stats_t *out)
{
    memset(out, 0, sizeof(*out));
    if (!g_have_counters) return -EOPNOTSUPP;
    strcpy(out->pool[0].name, "TCP_PCB");
    out->pool[0].used = g_used;
    out->pool[0].max = 4;
    out->npools = 1;
    strcpy(out->mem.name, "HEAP");
    out->mem.used = g_used * 2;
    out->has_mem = 1;
    return 0;
}

static size_t slurp(char *buf, size_t cap)
{
    FILE *f = fopen(LWIPSTATS_FILE, "r");
    if (!f) return 0;
    size_t n = fread(buf, 1, cap - 1, f);
    fclose(f);
    buf[n] = '\0';
    return n;
}

static void test_the_file_holds_memp_rows_and_the_mem_line_after_a_refresh(void)
{
    char buf[LWIPSTATS_FILE_SIZE + 8];
    g_have_counters = 1;
    g_used = 1;
    CHECK_INT(lwipstats_create(), 0);
    CHECK_INT(slurp(buf, sizeof(buf)), LWIPSTATS_FILE_SIZE);
    CHECK(strstr(buf, "memp TCP_PCB used 1 max 4 err 0\n") != NULL);
    CHECK(strstr(buf, "mem heap avail 0 used 2 max 0 err 0\n") != NULL);

    g_used = 3;
    lwipstats_publish();
    CHECK_INT(slurp(buf, sizeof(buf)), LWIPSTATS_FILE_SIZE);
    CHECK(strstr(buf, "memp TCP_PCB used 3 max 4 err 0\n") != NULL);
    CHECK(strstr(buf, "mem heap avail 0 used 6 max 0 err 0\n") != NULL);
}

static void test_a_lwip_without_counters_says_so_instead_of_reading_back_blank(void)
{
    char buf[LWIPSTATS_FILE_SIZE + 8];
    g_have_counters = 0;
    CHECK_INT(lwipstats_create(), 0);
    CHECK_INT(slurp(buf, sizeof(buf)), LWIPSTATS_FILE_SIZE);
    CHECK(strstr(buf, "lwipstats unavailable") != NULL);
    CHECK(strstr(buf, "memp") == NULL);
}

int main(void)
{
    mkdir("test_lwipstats_dir", 0755);
    test_the_file_holds_memp_rows_and_the_mem_line_after_a_refresh();
    test_a_lwip_without_counters_says_so_instead_of_reading_back_blank();
    return t_report("test_lwipstats_file");
}
