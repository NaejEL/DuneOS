/*
 * The calibration build's live-block summary (kernel/.../heap_blocks.c), as shipped: blocks summed
 * by allocating caller, the difference between two snapshots, and the klog lines.
 */
#include <string.h>

#include "duneos/heap_blocks.h"
#include "tassert.h"

static void test_blocks_are_summed_by_caller(void)
{
    heap_snapshot_t s;
    heap_snapshot_clear(&s);
    heap_snapshot_add(&s, 0x400d0000u, 0x400e0000u, 100);
    heap_snapshot_add(&s, 0x400d0000u, 0x400e0000u, 28);
    heap_snapshot_add(&s, 0x400d1000u, 0, 64);
    CHECK_INT(s.n, 2);
    CHECK_INT(s.row[0].count, 2);
    CHECK_INT(s.row[0].bytes, 128);
    CHECK_INT(s.row[1].bytes, 64);
}

static void test_a_caller_past_the_table_goes_to_the_overflow_row(void)
{
    heap_snapshot_t s;
    heap_snapshot_clear(&s);
    for (uintptr_t i = 0; i < HEAP_BLOCKS_CALLERS + 3; i++) heap_snapshot_add(&s, 0x1000u + i * 4, 0, 10);
    CHECK_INT(s.n, HEAP_BLOCKS_CALLERS);
    CHECK_INT(s.other_count, 3);
    CHECK_INT(s.other_bytes, 30);
}

static void test_the_diff_lists_what_grew_what_shrank_and_what_vanished_biggest_first(void)
{
    heap_snapshot_t a, b;
    heap_snapshot_clear(&a);
    heap_snapshot_clear(&b);
    heap_snapshot_add(&a, 0x10, 0, 100);
    heap_snapshot_add(&a, 0x20, 0, 50);
    heap_snapshot_add(&a, 0x30, 0, 8);
    heap_snapshot_add(&b, 0x10, 0, 100);
    heap_snapshot_add(&b, 0x20, 0, 50);
    heap_snapshot_add(&b, 0x20, 0, 50);
    heap_snapshot_add(&b, 0x40, 0x99, 1188);

    heap_delta_t d[8];
    size_t n = heap_snapshot_diff(&a, &b, d, 8);
    CHECK_INT(n, 3);
    CHECK_INT(d[0].caller, 0x40);
    CHECK_INT(d[0].parent, 0x99);
    CHECK_INT(d[0].dbytes, 1188);
    CHECK_INT(d[1].caller, 0x20);
    CHECK_INT(d[1].dbytes, 50);
    CHECK_INT(d[1].dcount, 1);
    CHECK_INT(d[2].caller, 0x30);
    CHECK_INT(d[2].dbytes, -8);
}

static void test_the_diff_keeps_the_biggest_when_the_output_is_short(void)
{
    heap_snapshot_t a, b;
    heap_snapshot_clear(&a);
    heap_snapshot_clear(&b);
    heap_snapshot_add(&b, 0x1, 0, 10);
    heap_snapshot_add(&b, 0x2, 0, 30);
    heap_snapshot_add(&b, 0x3, 0, 20);
    heap_delta_t d[2];
    CHECK_INT(heap_snapshot_diff(&a, &b, d, 2), 2);
    CHECK_INT(d[0].caller, 0x2);
    CHECK_INT(d[1].caller, 0x3);
}

static void test_the_lines_carry_the_figures_and_refuse_a_short_buffer(void)
{
    char line[128];
    heap_caller_t r = { 0x400d1234u, 0x400e0000u, 3, 1188 };
    CHECK(heap_snapshot_row_line(line, sizeof(line), "reap", &r) > 0);
    CHECK_STR(line, "heap blocks reap caller=0x400d1234 parent=0x400e0000 count=3 bytes=1188");
    heap_delta_t d = { 0x400d1234u, 0, -1, -64 };
    CHECK(heap_delta_line(line, sizeof(line), "reap", &d) > 0);
    CHECK_STR(line, "heap delta reap caller=0x400d1234 parent=0x0 dcount=-1 dbytes=-64");
    char tiny[16];
    CHECK_INT(heap_delta_line(tiny, sizeof(tiny), "reap", &d), 0);
}

static void test_the_small_line_sums_the_callers_the_log_leaves_out(void)
{
    heap_snapshot_t s;
    heap_snapshot_clear(&s);
    heap_snapshot_add(&s, 0x400d0000u, 0, 5000);
    heap_snapshot_add(&s, 0x400d1000u, 0, 300);
    heap_snapshot_add(&s, 0x400d1000u, 0, 100);
    heap_snapshot_add(&s, 0x400d2000u, 0, 999);
    heap_snapshot_add(&s, 0x400d3000u, 0, 1000);
    s.other_count = 2;
    s.other_bytes = 40;
    char line[96];
    CHECK(heap_snapshot_small_line(line, sizeof(line), "boot-set", &s, 1000) > 0);
    CHECK_STR(line, "heap small boot-set callers=2 count=5 bytes=1439");
    char tiny[16];
    CHECK_INT(heap_snapshot_small_line(tiny, sizeof(tiny), "boot-set", &s, 1000), 0);
}

int main(void)
{
    test_blocks_are_summed_by_caller();
    test_a_caller_past_the_table_goes_to_the_overflow_row();
    test_the_diff_lists_what_grew_what_shrank_and_what_vanished_biggest_first();
    test_the_diff_keeps_the_biggest_when_the_output_is_short();
    test_the_lines_carry_the_figures_and_refuse_a_short_buffer();
    test_the_small_line_sums_the_callers_the_log_leaves_out();
    return t_report("test_heap_blocks");
}
