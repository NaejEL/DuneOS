/*
 * kernel/duneos_loader/src/exec_write.c — the plain ESP32's word-only writes into
 * the exec pool, from the shipped source. The fake memory aborts on any access
 * that is not an aligned 32-bit load or store, the way IRAM-only RAM faults.
 */

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "duneos/exec_write.h"
#include "duneos/reloc_slot0.h"
#include "tassert.h"

#define BASE  0x40080000u
#define WORDS 16u

typedef struct {
    uint32_t w[WORDS];
    unsigned loads, stores;
} fake_t;

static void fault(const char *what, uintptr_t a)
{
    fprintf(stderr, "  FAULT %s at 0x%lx\n", what, (unsigned long)a);
    abort();
}

static uint32_t *slot(fake_t *f, uintptr_t a, const char *what)
{
    if ((a & 3u) != 0 || a < BASE || a >= BASE + 4u * WORDS) fault(what, a);
    return &f->w[(a - BASE) / 4u];
}

static uint32_t fake_load(void *ctx, uintptr_t a)
{
    fake_t *f = ctx;
    f->loads++;
    return *slot(f, a, "load");
}

static void fake_store(void *ctx, uintptr_t a, uint32_t v)
{
    fake_t *f = ctx;
    f->stores++;
    *slot(f, a, "store") = v;
}

static duneos_exec_mem_t mem_of(fake_t *f)
{
    duneos_exec_mem_t m = { fake_load, fake_store, f };
    return m;
}

static void seed(fake_t *f, uint8_t ref[4 * WORDS])
{
    memset(f, 0, sizeof(*f));
    for (unsigned i = 0; i < 4 * WORDS; i++) ref[i] = (uint8_t)(0xA0u + i * 7u);
    for (unsigned i = 0; i < WORDS; i++)
        f->w[i] = (uint32_t)ref[4 * i] | ((uint32_t)ref[4 * i + 1] << 8) |
                  ((uint32_t)ref[4 * i + 2] << 16) | ((uint32_t)ref[4 * i + 3] << 24);
}

static void to_bytes(const fake_t *f, uint8_t out[4 * WORDS])
{
    for (unsigned i = 0; i < WORDS; i++)
        for (unsigned k = 0; k < 4; k++) out[4 * i + k] = (uint8_t)(f->w[i] >> (8 * k));
}

static void test_write_matches_a_bytewise_copy_at_every_offset_and_length(void)
{
    for (unsigned off = 0; off < 4; off++) {
        for (unsigned len = 1; len <= 21; len++) {
            fake_t f;
            uint8_t ref[4 * WORDS], got[4 * WORDS], src[32];
            seed(&f, ref);
            for (unsigned i = 0; i < len; i++) src[i] = (uint8_t)(i * 13u + 5u);
            memcpy(ref + 8 + off, src, len);
            duneos_exec_mem_t m = mem_of(&f);
            duneos_exec_mem_write(&m, BASE + 8 + off, src, len);
            to_bytes(&f, got);
            CHECK(memcmp(ref, got, sizeof(ref)) == 0);
        }
    }
}

static void test_fill_matches_a_bytewise_fill(void)
{
    for (unsigned off = 0; off < 4; off++) {
        for (unsigned len = 1; len <= 13; len++) {
            fake_t f;
            uint8_t ref[4 * WORDS], got[4 * WORDS];
            seed(&f, ref);
            memset(ref + 4 + off, 0, len);
            duneos_exec_mem_t m = mem_of(&f);
            duneos_exec_mem_fill(&m, BASE + 4 + off, 0, len);
            to_bytes(&f, got);
            CHECK(memcmp(ref, got, sizeof(ref)) == 0);
        }
    }
}

static void test_a_whole_word_write_does_not_read_first(void)
{
    fake_t f;
    uint8_t ref[4 * WORDS], src[8] = { 1, 2, 3, 4, 5, 6, 7, 8 };
    seed(&f, ref);
    duneos_exec_mem_t m = mem_of(&f);
    duneos_exec_mem_write(&m, BASE + 16, src, 8);
    CHECK_INT(f.loads, 0);
    CHECK_INT(f.stores, 2);
}

static void test_relocation_words_patch_at_every_alignment(void)
{
    for (unsigned off = 0; off < 4; off++) {
        fake_t f;
        uint8_t ref[4 * WORDS], got[4 * WORDS];
        seed(&f, ref);
        uint32_t before = (uint32_t)ref[12 + off] | ((uint32_t)ref[13 + off] << 8) |
                          ((uint32_t)ref[14 + off] << 16) | ((uint32_t)ref[15 + off] << 24);
        uint32_t want = before + 0x3FF00123u;
        for (unsigned k = 0; k < 4; k++) ref[12 + off + k] = (uint8_t)(want >> (8 * k));
        duneos_exec_mem_t m = mem_of(&f);
        duneos_exec_mem_add_u32(&m, BASE + 12 + off, 0x3FF00123u);
        to_bytes(&f, got);
        CHECK(memcmp(ref, got, sizeof(ref)) == 0);

        seed(&f, ref);
        want = before - 0x1000u;
        for (unsigned k = 0; k < 4; k++) ref[12 + off + k] = (uint8_t)(want >> (8 * k));
        duneos_exec_mem_sub_u32(&m, BASE + 12 + off, 0x1000u);
        to_bytes(&f, got);
        CHECK(memcmp(ref, got, sizeof(ref)) == 0);

        seed(&f, ref);
        for (unsigned k = 0; k < 4; k++) ref[12 + off + k] = 0;
        duneos_exec_mem_write_u32(&m, BASE + 12 + off, 0);
        to_bytes(&f, got);
        CHECK(memcmp(ref, got, sizeof(ref)) == 0);
    }
}

static int slot0_like(uint8_t *insn, void *arg)
{
    int *rc = arg;
    if (*rc != 0) return *rc;
    insn[1] = 0x11;
    insn[2] = 0x22;
    return 0;
}

static void test_a_three_byte_instruction_straddling_two_words(void)
{
    for (unsigned off = 0; off < 4; off++) {
        fake_t f;
        uint8_t ref[4 * WORDS], got[4 * WORDS];
        int rc = 0;
        seed(&f, ref);
        ref[20 + off + 1] = 0x11;
        ref[20 + off + 2] = 0x22;
        duneos_exec_mem_t m = mem_of(&f);
        CHECK_INT(duneos_exec_mem_patch_bytes(&m, BASE + 20 + off, 3, slot0_like, &rc), 0);
        to_bytes(&f, got);
        CHECK(memcmp(ref, got, sizeof(ref)) == 0);
    }
}

static void test_a_refused_patch_writes_nothing(void)
{
    fake_t f;
    uint8_t ref[4 * WORDS], got[4 * WORDS];
    int rc = -22;
    seed(&f, ref);
    duneos_exec_mem_t m = mem_of(&f);
    CHECK_INT(duneos_exec_mem_patch_bytes(&m, BASE + 21, 3, slot0_like, &rc), -22);
    CHECK_INT(f.stores, 0);
    to_bytes(&f, got);
    CHECK(memcmp(ref, got, sizeof(ref)) == 0);
}

typedef struct { uint32_t pc, target; } slot0_arg_t;

static int shipped_slot0(uint8_t *insn, void *arg)
{
    const slot0_arg_t *a = arg;
    return duneos_reloc_slot0_op(insn, a->pc, a->target);
}

static void test_the_shipped_slot0_patch_on_word_only_memory(void)
{
    static const uint8_t ops[] = { 0x31, 0x05 };
    for (unsigned c = 0; c < 2; c++) {
        for (unsigned off = 0; off < 4; off++) {
            fake_t f;
            uint8_t ref[4 * WORDS], got[4 * WORDS];
            seed(&f, ref);
            uint32_t pc = BASE + 20 + off;
            duneos_exec_mem_t m = mem_of(&f);
            duneos_exec_mem_write(&m, pc, &ops[c], 1);
            uint32_t aligned = (pc + (c == 0 ? 3u : 4u)) & ~3u;
            slot0_arg_t a = { pc, aligned + 0x20u };
            CHECK_INT(duneos_exec_mem_patch_bytes(&m, pc, 3, shipped_slot0, &a), 0);
            to_bytes(&f, got);
            int32_t words = (int32_t)(a.target - aligned) >> 2;
            if (c == 0) {
                ref[20 + off] = ops[c];
                ref[20 + off + 1] = (uint8_t)(words & 0xFF);
                ref[20 + off + 2] = (uint8_t)((words >> 8) & 0xFF);
            } else {
                ref[20 + off] = (uint8_t)((ops[c] & 0x3Fu) | ((uint32_t)(words & 3) << 6));
                ref[20 + off + 1] = (uint8_t)((words >> 2) & 0xFF);
                ref[20 + off + 2] = (uint8_t)((words >> 10) & 0xFF);
            }
            CHECK(memcmp(ref, got, sizeof(ref)) == 0);
        }
    }
}

static void test_the_shipped_slot0_refusal_writes_nothing(void)
{
    fake_t f;
    uint8_t ref[4 * WORDS], got[4 * WORDS];
    seed(&f, ref);
    duneos_exec_mem_t m = mem_of(&f);
    static const uint8_t l32r = 0x31;
    duneos_exec_mem_write(&m, BASE + 21, &l32r, 1);
    ref[21] = l32r;
    unsigned stores = f.stores;
    slot0_arg_t a = { BASE + 21, BASE + 26 };
    CHECK(duneos_exec_mem_patch_bytes(&m, BASE + 21, 3, shipped_slot0, &a) != 0);
    CHECK_INT(f.stores, stores);
    to_bytes(&f, got);
    CHECK(memcmp(ref, got, sizeof(ref)) == 0);
}

int main(void)
{
    test_write_matches_a_bytewise_copy_at_every_offset_and_length();
    test_fill_matches_a_bytewise_fill();
    test_a_whole_word_write_does_not_read_first();
    test_relocation_words_patch_at_every_alignment();
    test_a_three_byte_instruction_straddling_two_words();
    test_a_refused_patch_writes_nothing();
    test_the_shipped_slot0_patch_on_word_only_memory();
    test_the_shipped_slot0_refusal_writes_nothing();
    return t_report("test_exec_write");
}
