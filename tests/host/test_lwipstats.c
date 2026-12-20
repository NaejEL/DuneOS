/*
 * The calibration build's lwIP counters file (kernel/.../drivers/net/lwipstats.c),
 * formatter only: fixed size, one row per memp pool, the pbuf pools apart, the heap.
 */
#include <string.h>

#include "lwipstats.h"
#include "tassert.h"

static void row(hal_lwip_stat_row_t *r, const char *name, unsigned avail, unsigned used,
                unsigned max, unsigned err)
{
    memset(r, 0, sizeof(*r));
    strcpy(r->name, name);
    r->avail = avail;
    r->used = used;
    r->max = max;
    r->err = err;
}

static void test_the_text_has_a_row_per_pool_the_pbufs_and_the_heap(void)
{
    hal_lwip_stats_t s;
    memset(&s, 0, sizeof(s));
    row(&s.pool[0], "TCP_PCB", 16, 3, 5, 0);
    row(&s.pool[1], "PBUF_POOL", 16, 2, 9, 1);
    row(&s.pool[2], "UDP_PCB", 16, 1, 2, 0);
    s.npools = 3;
    row(&s.mem, "HEAP", 15000, 4000, 7000, 2);
    s.has_mem = 1;

    char out[LWIPSTATS_FILE_SIZE + 1] = { 0 };
    size_t n = lwipstats_format(out, LWIPSTATS_FILE_SIZE, &s);
    CHECK(n > 0 && n < LWIPSTATS_FILE_SIZE - 1);
    CHECK(strstr(out, "memp TCP_PCB used 3 max 5 err 0\n") != NULL);
    CHECK(strstr(out, "memp UDP_PCB used 1 max 2 err 0\n") != NULL);
    CHECK(strstr(out, "pbuf PBUF_POOL used 2 max 9 err 1\n") != NULL);
    CHECK(strstr(out, "memp PBUF_POOL") == NULL);
    CHECK(strstr(out, "mem heap avail 15000 used 4000 max 7000 err 2\n") != NULL);
    CHECK(strstr(out, "pbuf") > strstr(out, "memp UDP_PCB"));
}

static void test_the_file_has_a_fixed_size_whatever_it_holds(void)
{
    hal_lwip_stats_t empty, full;
    memset(&empty, 0, sizeof(empty));
    memset(&full, 0, sizeof(full));
    for (unsigned i = 0; i < HAL_LWIP_STATS_POOLS; i++) {
        row(&full.pool[i], "A_FAIRLY_LONG", 99999, 99999, 99999, 99999);
        full.pool[i].name[0] = (char)('A' + i);
    }
    full.npools = HAL_LWIP_STATS_POOLS;
    full.has_mem = 1;
    row(&full.mem, "HEAP", 1, 2, 3, 4);

    char a[LWIPSTATS_FILE_SIZE + 1] = { 0 }, b[LWIPSTATS_FILE_SIZE + 1] = { 0 };
    lwipstats_format(a, LWIPSTATS_FILE_SIZE, &empty);
    lwipstats_format(b, LWIPSTATS_FILE_SIZE, &full);
    CHECK_INT(strlen(a), LWIPSTATS_FILE_SIZE);
    CHECK_INT(strlen(b), LWIPSTATS_FILE_SIZE);
    CHECK_INT(a[LWIPSTATS_FILE_SIZE - 1], '\n');
    CHECK_INT(b[LWIPSTATS_FILE_SIZE - 1], '\n');
}

static void test_a_buffer_too_small_for_every_row_is_cut_on_a_row_boundary(void)
{
    hal_lwip_stats_t s;
    memset(&s, 0, sizeof(s));
    for (unsigned i = 0; i < 6; i++) row(&s.pool[i], "POOL", 1, 1, 1, 1);
    s.npools = 6;

    char out[97] = { 0 };
    size_t n = lwipstats_format(out, 96, &s);
    CHECK(n < 95);
    CHECK_INT(strlen(out), 96);
    CHECK_INT(out[95], '\n');
    CHECK_INT(lwipstats_format(out, 32, &s), 0);
}

int main(void)
{
    test_the_text_has_a_row_per_pool_the_pbufs_and_the_heap();
    test_the_file_has_a_fixed_size_whatever_it_holds();
    test_a_buffer_too_small_for_every_row_is_cut_on_a_row_boundary();
    return t_report("test_lwipstats");
}
