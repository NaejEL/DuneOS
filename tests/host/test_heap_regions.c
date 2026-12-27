/*
 * The calibration build's heap region line (kernel/.../heap_regions_fmt.c), as shipped: start,
 * size, free, largest, caps and costs of one region, cut cleanly when the buffer is short.
 */
#include <string.h>

#include "duneos/heap_regions.h"
#include "tassert.h"

static void test_the_line_names_the_label_the_region_and_its_figures(void)
{
    hal_heap_region_t r = { .start = 0x3ffb0000u, .size = 175832, .free = 61892, .largest = 36864,
                            .caps = 0x1002u, .table = 272, .idf_table = 960, .idf_rounding = 812 };
    char line[192];
    size_t n = duneos_heap_region_line(line, sizeof(line), "kernel-ready", 1, &r);
    CHECK(n > 0);
    CHECK_STR(line, "heap kernel-ready region 1 start=0x3ffb0000 size=175832 free=61892 "
                    "largest=36864 caps=0x00001002 table=272 idf_table=960 idf_rounding=812");
    CHECK_INT(strlen(line), n);
}

static void test_a_buffer_too_short_gives_nothing_rather_than_a_cut_line(void)
{
    hal_heap_region_t r = { .start = 1, .size = 2, .free = 3, .largest = 4, .caps = 5 };
    char line[16];
    CHECK_INT(duneos_heap_region_line(line, sizeof(line), "boot-set", 0, &r), 0);
}

int main(void)
{
    test_the_line_names_the_label_the_region_and_its_figures();
    test_a_buffer_too_short_gives_nothing_rather_than_a_cut_line();
    return t_report("test_heap_regions");
}
