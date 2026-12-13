/*
 * test_osal_mem.c — the host OSAL allocator (OSAL-02, AC3).
 *
 * The capability classes (INTERNAL/EXTERNAL/EXEC/…) collapse onto the libc heap
 * on the host, so this pins the contract the kernel relies on: every alloc call
 * yields memory osal_mem_free accepts, aligned allocations honour the
 * alignment, calloc zeroes and rejects overflow, realloc preserves content, and
 * the flag values the core passes are distinct.
 */
#include <stdint.h>
#include <string.h>

#include "duneos/osal.h"
#include "tassert.h"

static void test_flag_values_distinct(void)
{
    CHECK_INT(OSAL_MEM_INTERNAL, 0);
    const uint32_t f[] = { OSAL_MEM_INTERNAL, OSAL_MEM_EXTERNAL, OSAL_MEM_EXEC,
                           OSAL_MEM_DMA, OSAL_MEM_ANY, OSAL_MEM_BYTE };
    for (size_t i = 0; i < sizeof f / sizeof f[0]; i++)
        for (size_t j = i + 1; j < sizeof f / sizeof f[0]; j++)
            CHECK(f[i] != f[j]);
}

static void test_flags_are_single_bits(void)
{
    const uint32_t cls[] = { OSAL_MEM_EXTERNAL, OSAL_MEM_EXEC, OSAL_MEM_DMA,
                             OSAL_MEM_ANY, OSAL_MEM_BYTE };
    CHECK(osal_mem_class_valid(OSAL_MEM_INTERNAL));
    for (size_t i = 0; i < sizeof cls / sizeof cls[0]; i++) {
        CHECK(osal_mem_class_valid(cls[i]));
        CHECK_INT(cls[i] & (cls[i] - 1u), 0);
    }
}

static void test_combined_or_unknown_flags_rejected(void)
{
    const uint32_t bad[] = { OSAL_MEM_EXTERNAL | OSAL_MEM_EXEC,
                             OSAL_MEM_DMA | OSAL_MEM_BYTE,
                             OSAL_MEM_BYTE << 1, 0x100u, UINT32_MAX };
    for (size_t i = 0; i < sizeof bad / sizeof bad[0]; i++) {
        CHECK(!osal_mem_class_valid(bad[i]));
        CHECK(osal_mem_alloc(16, bad[i]) == NULL);
        CHECK(osal_mem_calloc(4, 4, bad[i]) == NULL);
        CHECK(osal_mem_realloc(NULL, 16, bad[i]) == NULL);
        CHECK(osal_mem_aligned_alloc(16, 16, bad[i]) == NULL);
    }
}

static void test_alloc_free_every_class(void)
{
    const uint32_t f[] = { OSAL_MEM_INTERNAL, OSAL_MEM_EXTERNAL, OSAL_MEM_ANY };
    for (size_t i = 0; i < sizeof f / sizeof f[0]; i++) {
        uint8_t *p = osal_mem_alloc(64, f[i]);
        CHECK(p != NULL);
        if (p) {
            memset(p, 0xA5, 64);
            CHECK_INT(p[63], 0xA5);
        }
        osal_mem_free(p);
    }
    osal_mem_free(NULL);
}

static void test_aligned_alloc(void)
{
    const size_t aligns[] = { 16, 32, 64 };
    for (size_t i = 0; i < sizeof aligns / sizeof aligns[0]; i++) {
        void *p = osal_mem_aligned_alloc(aligns[i], 100, OSAL_MEM_INTERNAL);
        CHECK(p != NULL);
        CHECK_INT((uintptr_t)p % aligns[i], 0);
        osal_mem_free(p);
    }
}

static void test_calloc_zeroes_and_rejects_overflow(void)
{
    uint8_t *p = osal_mem_calloc(8, 8, OSAL_MEM_INTERNAL);
    CHECK(p != NULL);
    int zero = 1;
    for (int i = 0; p && i < 64; i++)
        if (p[i]) zero = 0;
    CHECK(zero);
    osal_mem_free(p);

    CHECK(osal_mem_calloc(SIZE_MAX / 2, 4, OSAL_MEM_INTERNAL) == NULL);
}

static void test_realloc_keeps_content(void)
{
    uint8_t *p = osal_mem_alloc(16, OSAL_MEM_ANY);
    CHECK(p != NULL);
    if (!p) return;
    for (int i = 0; i < 16; i++) p[i] = (uint8_t)i;
    p = osal_mem_realloc(p, 4096, OSAL_MEM_ANY);
    CHECK(p != NULL);
    if (!p) return;
    int same = 1;
    for (int i = 0; i < 16; i++)
        if (p[i] != (uint8_t)i) same = 0;
    CHECK(same);
    osal_mem_free(p);
}

static void test_info_fills_struct(void)
{
    osal_mem_info_t in;
    memset(&in, 0xFF, sizeof in);
    osal_mem_info(OSAL_MEM_INTERNAL, &in);
    CHECK_INT(in.total_free, 0);
    CHECK_INT(in.largest_free, 0);
}

int main(void)
{
    test_flag_values_distinct();
    test_flags_are_single_bits();
    test_combined_or_unknown_flags_rejected();
    test_alloc_free_every_class();
    test_aligned_alloc();
    test_calloc_zeroes_and_rejects_overflow();
    test_realloc_keeps_content();
    test_info_fills_struct();
    return t_report("test_osal_mem");
}
