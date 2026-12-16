/*
 * test_exec_psram.c — PSRAM-EXEC-01 (AC6): the data-bus to instruction-bus
 * translation and the line rounding, compiled from the shipped source.
 */
#include <errno.h>
#include <stdint.h>

#include "duneos/exec_psram.h"
#include "tassert.h"

static void test_in_window_maps(void)
{
    uint32_t ibus = 0;
    CHECK_INT(exec_psram_ibus_addr(0x3C000000u, 64, &ibus), 0);
    CHECK_INT(ibus, 0x42000000u);
    CHECK_INT(exec_psram_ibus_addr(0x3D123440u, 0x1000, &ibus), 0);
    CHECK_INT(ibus, 0x43123440u);
    CHECK_INT(exec_psram_ibus_addr(0x3E000000u - 64u, 64, &ibus), 0);
    CHECK_INT(ibus, 0x44000000u - 64u);
}

static void test_out_of_window_refused(void)
{
    uint32_t ibus = 0xDEADBEEFu;
    CHECK_INT(exec_psram_ibus_addr(0x3BFFFFC0u, 64, &ibus), -EINVAL);
    CHECK_INT(exec_psram_ibus_addr(0x3E000000u, 64, &ibus), -EINVAL);
    CHECK_INT(exec_psram_ibus_addr(0x3FC88000u, 64, &ibus), -EINVAL);
    CHECK_INT(exec_psram_ibus_addr(0x42000000u, 64, &ibus), -EINVAL);
    CHECK_INT(ibus, 0xDEADBEEFu);
}

static void test_block_crossing_window_end_refused(void)
{
    uint32_t ibus = 0;
    CHECK_INT(exec_psram_ibus_addr(0x3E000000u - 64u, 65, &ibus), -EINVAL);
    CHECK_INT(exec_psram_ibus_addr(0x3D000000u, 0x2000000u, &ibus), -EINVAL);
    CHECK_INT(exec_psram_ibus_addr(0x3C000000u, SIZE_MAX, &ibus), -EINVAL);
}

static void test_zero_length_and_null_refused(void)
{
    uint32_t ibus = 0;
    CHECK_INT(exec_psram_ibus_addr(0x3C000000u, 0, &ibus), -EINVAL);
    CHECK_INT(exec_psram_ibus_addr(0x3C000000u, 64, NULL), -EINVAL);
}

static void test_round_up_to_line(void)
{
    size_t r = 0;
    CHECK_INT(exec_psram_round_size(1, &r), 0);
    CHECK_INT(r, EXEC_PSRAM_LINE);
    CHECK_INT(exec_psram_round_size(EXEC_PSRAM_LINE, &r), 0);
    CHECK_INT(r, EXEC_PSRAM_LINE);
    CHECK_INT(exec_psram_round_size(EXEC_PSRAM_LINE + 1u, &r), 0);
    CHECK_INT(r, 2u * EXEC_PSRAM_LINE);
    CHECK_INT(exec_psram_round_size(20000, &r), 0);
    CHECK_INT(r % EXEC_PSRAM_LINE, 0);
    CHECK(r >= 20000 && r < 20000 + EXEC_PSRAM_LINE);
}

static void test_round_zero_and_overflow_refused(void)
{
    size_t r = 7;
    CHECK_INT(exec_psram_round_size(0, &r), -EINVAL);
    CHECK_INT(exec_psram_round_size(SIZE_MAX, &r), -EOVERFLOW);
    CHECK_INT(exec_psram_round_size(16, NULL), -EINVAL);
    CHECK_INT(r, 7);
}

int main(void)
{
    test_in_window_maps();
    test_out_of_window_refused();
    test_block_crossing_window_end_refused();
    test_zero_length_and_null_refused();
    test_round_up_to_line();
    test_round_zero_and_overflow_refused();
    return t_report("test_exec_psram");
}
