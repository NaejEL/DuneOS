/*
 * arch/arm_cortex_m/reloc/loader_reloc_arm.c — the relocations of an Arm app. The expected words are GNU as's for
 * the same instruction and distance, written as a little-endian word (first halfword low).
 */
#include <errno.h>
#include <stdint.h>
#include <string.h>

#include "loader_reloc_arm.h"
#include "tassert.h"

#define BL_SELF 0xFFFEF7FFu   /* bl with the addend -4 the assembler leaves */
#define BW_SELF 0xBFFEF7FFu
#define THUMB   1u

static uint32_t apply(uint32_t word, uint32_t pc, uint32_t sym, uint8_t type, int want)
{
    CHECK_INT(arm_reloc_apply((uint8_t *)&word, pc, sym, type), want);
    return word;
}

static void test_branches(void)
{
    CHECK(apply(BL_SELF, 0x100, 0x12344 | THUMB, R_ARM_THM_CALL, 0) == 0xF920F012u);
    CHECK(apply(BW_SELF, 0x104, 0x12344 | THUMB, R_ARM_THM_JUMP24, 0) == 0xB91EF012u);
    CHECK(apply(BL_SELF, 0x108, 0 | THUMB, R_ARM_THM_CALL, 0) == 0xFF7AF7FFu);
    CHECK(apply(BL_SELF, 0x10C, 0xFFFFF0 | THUMB, R_ARM_THM_CALL, 0) == 0xD770F3FFu);
}

/* The kernel in flash is out of reach: the place is left alone for the veneer. */
static void test_out_of_reach(void)
{
    CHECK(apply(BL_SELF, 0x20010000, 0x10001000 | THUMB, R_ARM_THM_CALL, -ERANGE) == BL_SELF);
    CHECK(apply(BL_SELF, 0x20000000, 0x21000002 | THUMB, R_ARM_THM_CALL, 0) != BL_SELF);
    CHECK(apply(BL_SELF, 0x20000000, 0x21000006 | THUMB, R_ARM_THM_CALL, -ERANGE) == BL_SELF);
    CHECK(apply(BL_SELF, 0x21000000, 0x20000004 | THUMB, R_ARM_THM_CALL, 0) != BL_SELF);
    CHECK(apply(BL_SELF, 0x21000000, 0x20000002 | THUMB, R_ARM_THM_CALL, -ERANGE) == BL_SELF);
}

static void test_undefined_weak_call_is_a_nop(void)
{
    CHECK(apply(BL_SELF, 0x20010000, 0, R_ARM_THM_CALL, 0) == 0x8000F3AFu);
}

static void test_words(void)
{
    CHECK(apply(0x10, 0, 0x20001000, R_ARM_ABS32, 0) == 0x20001010u);
    CHECK(apply(0, 0, 0x10002345, R_ARM_TARGET1, 0) == 0x10002345u);
    CHECK(apply(4, 0x20001000, 0x20000F00, R_ARM_REL32, 0) == 0xFFFFFF04u);
}

static void test_mov_pair(void)
{
    CHECK(apply(0x0300F240u, 0, 0x20021234, R_ARM_THM_MOVW_ABS_NC, 0) == 0x2334F241u);
    CHECK(apply(0x0300F2C0u, 0, 0x20021234, R_ARM_THM_MOVT_ABS, 0) == 0x0302F2C2u);
    CHECK(apply(0x0C00F240u, 0, 0x2002FFFF, R_ARM_THM_MOVW_ABS_NC, 0) == 0x7CFFF64Fu);
    /* Both halves carry the addend, sign-extended: here -4, borrowed from the high half. */
    CHECK(apply(0x73FCF64Fu, 0, 0x20020000, R_ARM_THM_MOVW_ABS_NC, 0) == 0x73FCF64Fu);
    CHECK(apply(0x73FCF6CFu, 0, 0x20020000, R_ARM_THM_MOVT_ABS, 0) == 0x0301F2C2u);
}

static void test_other_types(void)
{
    CHECK(apply(7, 0, 1, R_ARM_NONE, 0) == 7u);
    CHECK(apply(7, 0, 1, R_ARM_V4BX, 0) == 7u);
    CHECK(apply(7, 0, 1, 51 /* THM_JUMP19 */, -ENOTSUP) == 7u);
    CHECK_INT(arm_reloc_width(R_ARM_NONE), 0);
    CHECK_INT(arm_reloc_width(R_ARM_THM_CALL), 4);
}

static void test_unaligned_place(void)
{
    uint8_t b[8] = { 0 };
    uint32_t bl = BL_SELF, got;
    memcpy(b + 2, &bl, 4);
    CHECK_INT(arm_reloc_apply(b + 2, 0x102, 0x12346 | THUMB, R_ARM_THM_CALL), 0);
    memcpy(&got, b + 2, 4);
    CHECK(got == 0xF920F012u);
    CHECK(b[0] == 0 && b[1] == 0 && b[6] == 0 && b[7] == 0);
}

static void test_veneers(void)
{
    elf32_sym_t s[4] = { { 0 }, { .st_shndx = SHN_UNDEF, .st_size = 99 }, { .st_shndx = 3, .st_size = 40 },
                         { .st_shndx = SHN_UNDEF } };
    CHECK_INT(arm_veneer_assign(s, 4), 2);
    CHECK_INT(s[0].st_size, 0);
    CHECK_INT(s[1].st_size, 1);
    CHECK_INT(s[2].st_size, 40);
    CHECK_INT(s[3].st_size, 2);
    uint32_t v[2];
    arm_veneer_write((uint8_t *)v, 0x10001235);
    CHECK(v[0] == 0xF000F8DFu);
    CHECK(v[1] == 0x10001235u);
}

static void test_places(void)
{
    CHECK_INT(arm_place_offset(0, 8), 0);
    CHECK_INT(arm_place_offset(5, 1), 8);
    CHECK_INT(arm_place_offset(4, 8), 8);
    CHECK_INT(arm_place_offset(17, 64), 32);
}

int main(void)
{
    test_branches();
    test_out_of_reach();
    test_undefined_weak_call_is_a_nop();
    test_words();
    test_mov_pair();
    test_other_types();
    test_unaligned_place();
    test_veneers();
    test_places();
    return t_report("test_reloc_arm");
}
