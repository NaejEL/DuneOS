/*
 * duneos/heap_map.h — which idle RAM regions of the ESP32-S3 DuneOS takes (RAM-05), from the
 * shipped policy header and a region table built here.
 */

#include <errno.h>
#include <stdint.h>

#include "duneos/heap_map.h"
#include "tassert.h"

#define CAP_EXEC      (1u << 0)
#define CAP_RETENTION (1u << 1)
#define CAP_DATA      (1u << 4)
#define CAP_DMA       (1u << 5)

static const heap_map_window_t k_heap32 = { 0x3FCF0000u, 0x8000u };
static const heap_map_window_t k_pool16 = { 0x3C000000u, 0x4000u };

static heap_map_row_t row32(void)
{
    heap_map_row_t r = { 0x3FCF0000u, 0x8000u, "DRAM", { 0, CAP_DATA | CAP_DMA, 0 } };
    return r;
}

static heap_map_row_t row16(void)
{
    heap_map_row_t r = { 0x3C000000u, 0x4000u, "DRAM", { 0, CAP_DATA | CAP_DMA, 0 } };
    return r;
}

static heap_map_input_t input(heap_map_chip_t chip, unsigned kb, const heap_map_row_t *rows,
                              size_t n)
{
    heap_map_input_t in = {
        .chip = chip, .dcache_kb = kb, .heap32 = k_heap32, .pool16 = k_pool16,
        .rows = rows, .nrows = n, .forbidden_caps = CAP_EXEC | CAP_RETENTION,
    };
    return in;
}

static void test_s3_with_a_16k_cache_takes_both_regions(void)
{
    heap_map_row_t rows[] = { row32(), row16() };
    heap_map_input_t in = input(HEAP_MAP_CHIP_ESP32S3, 16, rows, 2);
    heap_map_plan_t plan;
    CHECK_INT(heap_map_plan(&in, &plan), 0);
    CHECK(plan.heap32);
    CHECK(plan.pool16);
    CHECK(plan.reason == NULL);
}

static void test_s3_with_a_32k_cache_takes_the_32k_region_only(void)
{
    heap_map_row_t rows[] = { row32() };
    heap_map_input_t in = input(HEAP_MAP_CHIP_ESP32S3, 32, rows, 1);
    heap_map_plan_t plan;
    CHECK_INT(heap_map_plan(&in, &plan), 0);
    CHECK(plan.heap32);
    CHECK(!plan.pool16);
}

static void test_everything_else_gets_none(void)
{
    heap_map_row_t rows[] = { row32(), row16() };
    heap_map_plan_t plan;
    heap_map_input_t s3_64 = input(HEAP_MAP_CHIP_ESP32S3, 64, rows, 2);
    CHECK_INT(heap_map_plan(&s3_64, &plan), -ENOTSUP);
    CHECK(!plan.heap32 && !plan.pool16 && plan.reason == NULL);
    heap_map_input_t esp32 = input(HEAP_MAP_CHIP_OTHER, 16, rows, 2);
    CHECK_INT(heap_map_plan(&esp32, &plan), -ENOTSUP);
    CHECK(!plan.heap32 && !plan.pool16);
    heap_map_input_t p4 = input(HEAP_MAP_CHIP_OTHER, 32, rows, 2);
    CHECK_INT(heap_map_plan(&p4, &plan), -ENOTSUP);
    CHECK(!plan.heap32 && !plan.pool16);
    heap_map_input_t odd = input(HEAP_MAP_CHIP_ESP32S3, 8, rows, 2);
    CHECK_INT(heap_map_plan(&odd, &plan), -ENOTSUP);
    CHECK(!plan.heap32 && !plan.pool16);
}

static void expect_refused(const heap_map_row_t *rows, size_t n, unsigned kb, const char *reason)
{
    heap_map_input_t in = input(HEAP_MAP_CHIP_ESP32S3, kb, rows, n);
    heap_map_plan_t plan;
    CHECK_INT(heap_map_plan(&in, &plan), -EINVAL);
    CHECK(!plan.heap32);
    CHECK(!plan.pool16);
    CHECK(plan.reason != NULL);
    if (plan.reason) CHECK_STR(plan.reason, reason);
}

static void test_a_table_that_differs_gives_none_and_a_reason(void)
{
    heap_map_row_t moved[] = { row32(), row16() };
    moved[0].start += 0x1000;
    expect_refused(moved, 2, 16, "region row starts elsewhere");

    heap_map_row_t resized[] = { row32(), row16() };
    resized[0].size = 0x4000;
    expect_refused(resized, 2, 16, "region row has another size");

    heap_map_row_t retyped[] = { row32(), row16() };
    retyped[0].type = "D/IRAM";
    expect_refused(retyped, 2, 16, "region row has another memory type");

    heap_map_row_t pool_moved[] = { row32(), row16() };
    pool_moved[1].start = 0x3C001000u;
    expect_refused(pool_moved, 2, 16, "region row starts elsewhere");

    heap_map_row_t pool_resized[] = { row32(), row16() };
    pool_resized[1].size = 0x2000;
    expect_refused(pool_resized, 2, 16, "region row has another size");

    heap_map_row_t pool_retyped[] = { row32(), row16() };
    pool_retyped[1].type = "RTC";
    expect_refused(pool_retyped, 2, 16, "region row has another memory type");

    heap_map_row_t missing[] = { row16() };
    expect_refused(missing, 1, 16, "no region row at the window");

    heap_map_row_t none[] = { row32() };
    expect_refused(none, 0, 32, "no region row at the window");

    heap_map_row_t twice[] = { row32(), row32() };
    expect_refused(twice, 2, 32, "several region rows overlap the window");

    heap_map_row_t nopool[] = { row32() };
    expect_refused(nopool, 1, 16, "no region row at the window");
}

static void test_the_32k_plan_carries_no_exec_or_retention(void)
{
    heap_map_row_t rows[] = { row32() };
    heap_map_input_t in = input(HEAP_MAP_CHIP_ESP32S3, 32, rows, 1);
    heap_map_plan_t plan;
    CHECK_INT(heap_map_plan(&in, &plan), 0);
    CHECK_INT(plan.heap32_caps[0], CAP_DATA | CAP_DMA);
    CHECK_INT(plan.heap32_caps[1], 0);
    CHECK_INT(plan.heap32_caps[2], 0);
    for (int p = 0; p < HEAP_MAP_PRIOS; p++)
        CHECK_INT(plan.heap32_caps[p] & (CAP_EXEC | CAP_RETENTION), 0);

    heap_map_row_t exec[] = { row32() };
    exec[0].caps[2] = CAP_EXEC;
    expect_refused(exec, 1, 32, "32 KB region type carries a forbidden capability");

    heap_map_row_t ret[] = { row32() };
    ret[0].caps[1] |= CAP_RETENTION;
    expect_refused(ret, 1, 32, "32 KB region type carries a forbidden capability");
}

static void test_a_region_type_not_at_medium_priority_is_refused(void)
{
    heap_map_row_t high[] = { row32() };
    high[0].caps[0] = CAP_DATA;
    expect_refused(high, 1, 32, "32 KB region type is not served at medium priority");

    heap_map_row_t empty[] = { row32() };
    memset(empty[0].caps, 0, sizeof empty[0].caps);
    expect_refused(empty, 1, 32, "32 KB region type is not served at medium priority");
}

static void test_a_psram_board_gets_none(void)
{
    heap_map_row_t rows[] = { row32(), row16() };
    heap_map_plan_t plan;
    for (unsigned kb = 16; kb <= 32; kb += 16) {
        heap_map_input_t in = input(HEAP_MAP_CHIP_ESP32S3, kb, rows, 2);
        in.psram = true;
        CHECK_INT(heap_map_plan(&in, &plan), -ENOTSUP);
        CHECK(!plan.heap32 && !plan.pool16 && plan.reason == NULL);
    }
}

static void test_a_row_beside_the_windows_does_not_count(void)
{
    heap_map_row_t rows[] = { row32(), { 0x3FC88000u, 0x68000u, "D/IRAM", { 0 } } };
    heap_map_input_t in = input(HEAP_MAP_CHIP_ESP32S3, 32, rows, 2);
    heap_map_plan_t plan;
    CHECK_INT(heap_map_plan(&in, &plan), 0);
    CHECK(plan.heap32);
}

int main(void)
{
    test_s3_with_a_16k_cache_takes_both_regions();
    test_s3_with_a_32k_cache_takes_the_32k_region_only();
    test_everything_else_gets_none();
    test_a_table_that_differs_gives_none_and_a_reason();
    test_the_32k_plan_carries_no_exec_or_retention();
    test_a_region_type_not_at_medium_priority_is_refused();
    test_a_row_beside_the_windows_does_not_count();
    test_a_psram_board_gets_none();
    return t_report("test_heap_map");
}
