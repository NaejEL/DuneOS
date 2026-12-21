/*
 * arch/riscv32/reloc/loader_reloc_riscv.c — the arithmetic of each RISC-V relocation the loader
 * applies, compiled from the shipped source. Every expected word is encoded by hand from the
 * RISC-V base ISA formats, not computed by the code under test.
 */

#include <errno.h>
#include <stdint.h>

#include "duneos/elf.h"
#include "loader_reloc_riscv.h"
#include "tassert.h"

#define AUIPC_RA   0x00000097u   /* auipc ra, 0 */
#define JALR_RA    0x000080E7u   /* jalr  ra, 0(ra) */
#define AUIPC_A0   0x00000517u   /* auipc a0, 0 */
#define LUI_A5     0x000007B7u   /* lui   a5, 0 */
#define ADDI_A5    0x00078793u   /* addi  a5, a5, 0 */
#define SW_A5_A4   0x00F72023u   /* sw    a5, 0(a4) */
#define LW_A0_A0   0x00052503u   /* lw    a0, 0(a0) */
#define SW_A1_A0   0x00B52023u   /* sw    a1, 0(a0) */

static void test_r32(void)
{
    riscv_reloc_ctx_t ctx;
    riscv_reloc_ctx_reset(&ctx);
    uint32_t w = 0xDEADBEEFu;
    CHECK_INT(riscv_reloc_apply(&ctx, &w, 0x1000, 0x3FC91234u, R_RISCV_32), 0);
    CHECK(w == 0x3FC91234u);
}

static void test_call(void)
{
    riscv_reloc_ctx_t ctx;
    riscv_reloc_ctx_reset(&ctx);

    uint32_t w[2] = { AUIPC_RA, JALR_RA };
    CHECK_INT(riscv_reloc_apply(&ctx, w, 0x1000, 0x1000 + 0x12345, R_RISCV_CALL), 0);
    CHECK(w[0] == 0x00012097u);
    CHECK(w[1] == 0x345080E7u);

    /* A low part of 0x800 or more is rounded into the high part: lo12 becomes -0x800. */
    uint32_t r[2] = { AUIPC_RA, JALR_RA };
    CHECK_INT(riscv_reloc_apply(&ctx, r, 0x1000, 0x1000 + 0x1800, R_RISCV_CALL_PLT), 0);
    CHECK(r[0] == 0x00002097u);
    CHECK(r[1] == 0x800080E7u);

    uint32_t b[2] = { AUIPC_RA, JALR_RA };
    CHECK_INT(riscv_reloc_apply(&ctx, b, 0x1000, 0x1000 - 4, R_RISCV_CALL), 0);
    CHECK(b[0] == 0x00000097u);
    CHECK(b[1] == 0xFFC080E7u);

    /* An unresolved target (0) leaves the pair untouched; the import check refuses it earlier. */
    uint32_t u[2] = { AUIPC_RA, JALR_RA };
    CHECK_INT(riscv_reloc_apply(&ctx, u, 0x1000, 0, R_RISCV_CALL), 0);
    CHECK(u[0] == AUIPC_RA);
    CHECK(u[1] == JALR_RA);
}

static void test_absolute_pair(void)
{
    riscv_reloc_ctx_t ctx;
    riscv_reloc_ctx_reset(&ctx);

    uint32_t lui = LUI_A5, addi = ADDI_A5, sw = SW_A5_A4;
    CHECK_INT(riscv_reloc_apply(&ctx, &lui,  0, 0x3FC91234u, R_RISCV_HI20), 0);
    CHECK_INT(riscv_reloc_apply(&ctx, &addi, 0, 0x3FC91234u, R_RISCV_LO12_I), 0);
    CHECK_INT(riscv_reloc_apply(&ctx, &sw,   0, 0x3FC91234u, R_RISCV_LO12_S), 0);
    CHECK(lui  == 0x3FC917B7u);
    CHECK(addi == 0x23478793u);
    CHECK(sw   == 0x22F72A23u);

    /* 0xFFF: lo12 is -1 and the high part is rounded up to 1. */
    uint32_t l2 = LUI_A5, a2 = ADDI_A5;
    CHECK_INT(riscv_reloc_apply(&ctx, &l2, 0, 0x00000FFFu, R_RISCV_HI20), 0);
    CHECK_INT(riscv_reloc_apply(&ctx, &a2, 0, 0x00000FFFu, R_RISCV_LO12_I), 0);
    CHECK(l2 == 0x000017B7u);
    CHECK(a2 == 0xFFF78793u);
}

static void test_pcrel_pair(void)
{
    riscv_reloc_ctx_t ctx;
    riscv_reloc_ctx_reset(&ctx);

    const uint32_t auipc_pc = 0x2000, target = 0x2000 + 0x4567;
    uint32_t hi = AUIPC_A0, lw = LW_A0_A0, sw = SW_A1_A0;
    CHECK_INT(riscv_reloc_apply(&ctx, &hi, auipc_pc, target, R_RISCV_PCREL_HI20), 0);
    CHECK(hi == 0x00004517u);

    /* PCREL_LO12 names the auipc by its address; target there is that address. */
    CHECK_INT(riscv_reloc_apply(&ctx, &lw, auipc_pc + 4, auipc_pc, R_RISCV_PCREL_LO12_I), 0);
    CHECK_INT(riscv_reloc_apply(&ctx, &sw, auipc_pc + 8, auipc_pc, R_RISCV_PCREL_LO12_S), 0);
    CHECK(lw == 0x56752503u);
    CHECK(sw == 0x56B523A3u);
}

static void test_pcrel_lo12_without_hi20(void)
{
    riscv_reloc_ctx_t ctx;
    riscv_reloc_ctx_reset(&ctx);
    uint32_t lw = LW_A0_A0;
    CHECK_INT(riscv_reloc_apply(&ctx, &lw, 0x2004, 0x2000, R_RISCV_PCREL_LO12_I), -ENOENT);
    CHECK(lw == LW_A0_A0);

    /* The cache is per relocation section: a reset forgets the pair. */
    uint32_t hi = AUIPC_A0;
    CHECK_INT(riscv_reloc_apply(&ctx, &hi, 0x2000, 0x2100, R_RISCV_PCREL_HI20), 0);
    riscv_reloc_ctx_reset(&ctx);
    CHECK_INT(riscv_reloc_apply(&ctx, &lw, 0x2004, 0x2000, R_RISCV_PCREL_LO12_I), -ENOENT);
}

static void test_hi20_ring_evicts_oldest(void)
{
    riscv_reloc_ctx_t ctx;
    riscv_reloc_ctx_reset(&ctx);
    for (uint32_t i = 0; i <= RISCV_HI20_CACHE; i++) {
        uint32_t hi = AUIPC_A0;
        CHECK_INT(riscv_reloc_apply(&ctx, &hi, 0x2000 + 8 * i, 0x4000, R_RISCV_PCREL_HI20), 0);
    }
    uint32_t lw = LW_A0_A0;
    CHECK_INT(riscv_reloc_apply(&ctx, &lw, 0x3000, 0x2000, R_RISCV_PCREL_LO12_I), -ENOENT);
    CHECK_INT(riscv_reloc_apply(&ctx, &lw, 0x3000, 0x2008, R_RISCV_PCREL_LO12_I), 0);
}

static void test_hints_and_refusals(void)
{
    riscv_reloc_ctx_t ctx;
    riscv_reloc_ctx_reset(&ctx);
    const uint8_t hints[] = { R_RISCV_NONE, R_RISCV_RELAX, R_RISCV_ALIGN };
    for (unsigned i = 0; i < sizeof hints; i++) {
        uint32_t w = 0x12345678u;
        CHECK_INT(riscv_reloc_apply(&ctx, &w, 0x1000, 0x2000, hints[i]), 0);
        CHECK(w == 0x12345678u);
        CHECK(riscv_reloc_supported(hints[i]));
    }

    const uint8_t refused[] = { R_RISCV_ADD32, R_RISCV_SUB32, R_RISCV_32_PCREL };
    for (unsigned i = 0; i < sizeof refused; i++) {
        uint32_t w = 0x12345678u;
        CHECK_INT(riscv_reloc_apply(&ctx, &w, 0x1000, 0x2000, refused[i]), -ENOTSUP);
        CHECK(w == 0x12345678u);
        CHECK(!riscv_reloc_supported(refused[i]));
    }
}

static void test_width(void)
{
    CHECK_INT(riscv_reloc_width(R_RISCV_CALL), 8);
    CHECK_INT(riscv_reloc_width(R_RISCV_CALL_PLT), 8);
    CHECK_INT(riscv_reloc_width(R_RISCV_32), 4);
    CHECK_INT(riscv_reloc_width(R_RISCV_PCREL_HI20), 4);
    CHECK_INT(riscv_reloc_width(R_RISCV_BRANCH), 4);
    CHECK_INT(riscv_reloc_width(R_RISCV_JAL), 4);
    CHECK_INT(riscv_reloc_width(R_RISCV_RVC_BRANCH), 2);
    CHECK_INT(riscv_reloc_width(R_RISCV_RVC_JUMP), 2);
}

/* Expected words are the ones riscv32-esp-elf-as emits for the same instruction and distance. */
#define PC 0x110000u

static int apply32(uint32_t insn, int32_t off, uint8_t type, uint32_t *out)
{
    riscv_reloc_ctx_t ctx;
    riscv_reloc_ctx_reset(&ctx);
    uint32_t w = insn;
    int rc = riscv_reloc_apply(&ctx, &w, PC, PC + (uint32_t)off, type);
    *out = w;
    return rc;
}

static void test_branch(void)
{
    uint32_t w;
    CHECK_INT(apply32(0x00B50063u, 4094, R_RISCV_BRANCH, &w), 0);
    CHECK(w == 0x7EB50FE3u);
    CHECK_INT(apply32(0x00B50063u, -4096, R_RISCV_BRANCH, &w), 0);
    CHECK(w == 0x80B50063u);
    CHECK_INT(apply32(0x00A59063u, 0x7C6, R_RISCV_BRANCH, &w), 0);
    CHECK(w == 0x7CA59363u);
    CHECK_INT(apply32(0x00A59063u, -0x7C6, R_RISCV_BRANCH, &w), 0);
    CHECK(w == 0x82A59DE3u);

    CHECK_INT(apply32(0x00B50063u, 4096, R_RISCV_BRANCH, &w), -ERANGE);
    CHECK(w == 0x00B50063u);
    CHECK_INT(apply32(0x00B50063u, -4098, R_RISCV_BRANCH, &w), -ERANGE);
    CHECK_INT(apply32(0x00B50063u, 3, R_RISCV_BRANCH, &w), -ERANGE);
}

static void test_jal(void)
{
    uint32_t w;
    CHECK_INT(apply32(0x000000EFu, 0x2468, R_RISCV_JAL, &w), 0);
    CHECK(w == 0x468020EFu);
    CHECK_INT(apply32(0x000000EFu, -0x100000, R_RISCV_JAL, &w), 0);
    CHECK(w == 0x800000EFu);
    CHECK_INT(apply32(0x000000EFu, 0xFFFFE, R_RISCV_JAL, &w), 0);
    CHECK(w == 0x7FFFF0EFu);
    CHECK_INT(apply32(0x0000006Fu, -0x2468, R_RISCV_JAL, &w), 0);
    CHECK(w == 0xB99FD06Fu);

    CHECK_INT(apply32(0x000000EFu, 0x100000, R_RISCV_JAL, &w), -ERANGE);
    CHECK_INT(apply32(0x000000EFu, -0x100002, R_RISCV_JAL, &w), -ERANGE);
    CHECK_INT(apply32(0x000000EFu, 1, R_RISCV_JAL, &w), -ERANGE);
    CHECK(w == 0x000000EFu);
}

static int apply16(uint16_t insn, int32_t off, uint8_t type, uint32_t *out)
{
    riscv_reloc_ctx_t ctx;
    riscv_reloc_ctx_reset(&ctx);
    uint32_t w = 0xA5A50000u | insn;
    int rc = riscv_reloc_apply(&ctx, &w, PC, PC + (uint32_t)off, type);
    *out = w;
    return rc;
}

static void test_rvc_branch(void)
{
    uint32_t w;
    CHECK_INT(apply16(0xC101u, 254, R_RISCV_RVC_BRANCH, &w), 0);
    CHECK(w == 0xA5A5CD7Du);
    CHECK_INT(apply16(0xC101u, -256, R_RISCV_RVC_BRANCH, &w), 0);
    CHECK(w == 0xA5A5D101u);
    CHECK_INT(apply16(0xE181u, 100, R_RISCV_RVC_BRANCH, &w), 0);
    CHECK(w == 0xA5A5E1B5u);
    CHECK_INT(apply16(0xE181u, -100, R_RISCV_RVC_BRANCH, &w), 0);
    CHECK(w == 0xA5A5FDD1u);

    CHECK_INT(apply16(0xC101u, 256, R_RISCV_RVC_BRANCH, &w), -ERANGE);
    CHECK_INT(apply16(0xC101u, -258, R_RISCV_RVC_BRANCH, &w), -ERANGE);
    CHECK_INT(apply16(0xC101u, 5, R_RISCV_RVC_BRANCH, &w), -ERANGE);
    CHECK(w == 0xA5A5C101u);
}

static void test_rvc_jump(void)
{
    uint32_t w;
    CHECK_INT(apply16(0xA001u, 2046, R_RISCV_RVC_JUMP, &w), 0);
    CHECK(w == 0xA5A5AFFDu);
    CHECK_INT(apply16(0xA001u, -2048, R_RISCV_RVC_JUMP, &w), 0);
    CHECK(w == 0xA5A5B001u);
    CHECK_INT(apply16(0xA001u, 0x7A, R_RISCV_RVC_JUMP, &w), 0);
    CHECK(w == 0xA5A5A8ADu);
    CHECK_INT(apply16(0x2001u, -0x7A, R_RISCV_RVC_JUMP, &w), 0);
    CHECK(w == 0xA5A53759u);

    CHECK_INT(apply16(0xA001u, 2048, R_RISCV_RVC_JUMP, &w), -ERANGE);
    CHECK_INT(apply16(0xA001u, -2050, R_RISCV_RVC_JUMP, &w), -ERANGE);
    CHECK_INT(apply16(0xA001u, 1, R_RISCV_RVC_JUMP, &w), -ERANGE);
    CHECK(w == 0xA5A5A001u);
}

static void test_branch_types_supported(void)
{
    CHECK(riscv_reloc_supported(R_RISCV_BRANCH));
    CHECK(riscv_reloc_supported(R_RISCV_JAL));
    CHECK(riscv_reloc_supported(R_RISCV_RVC_BRANCH));
    CHECK(riscv_reloc_supported(R_RISCV_RVC_JUMP));
}

static void test_float_abi_check(void)
{
    const uint32_t soft = 0x1u, single = 0x3u, dbl = 0x5u, rve = 0x1u | RISCV_EF_RVE;

    CHECK_INT(riscv_elf_abi_check(single, single), 0);
    CHECK_INT(riscv_elf_abi_check(soft, soft), 0);
    CHECK_INT(riscv_elf_abi_check(soft, single), -ENOTSUP);
    CHECK_INT(riscv_elf_abi_check(single, soft), -ENOTSUP);
    CHECK_INT(riscv_elf_abi_check(dbl, single), -ENOTSUP);
    CHECK_INT(riscv_elf_abi_check(rve, soft), -ENOTSUP);

    CHECK_STR(riscv_float_abi_name(soft), "soft");
    CHECK_STR(riscv_float_abi_name(single), "single");
    CHECK_STR(riscv_float_abi_name(dbl), "double");
}

static int straddles(uint32_t addr)
{
    return ((addr + 0x800u) >> 12) != ((addr + 4u + 0x800u) >> 12);
}

static void test_section_align(void)
{
    CHECK_INT(riscv_section_align(0), 4);
    CHECK_INT(riscv_section_align(1), 4);
    CHECK_INT(riscv_section_align(2), 4);
    CHECK_INT(riscv_section_align(4), 4);
    CHECK_INT(riscv_section_align(8), 8);
    CHECK_INT(riscv_section_align(16), 16);
    CHECK_INT(riscv_section_align(32), 16);
    CHECK_INT(riscv_section_align(4096), 16);
    CHECK_INT(riscv_section_align(6), 4);
    CHECK_INT(riscv_section_align(24), 16);

    CHECK_INT(riscv_place_offset(0, 8), 0);
    CHECK_INT(riscv_place_offset(4, 8), 8);
    CHECK_INT(riscv_place_offset(8, 8), 8);
    CHECK_INT(riscv_place_offset(20, 16), 32);
    CHECK_INT(riscv_place_offset(20, 64), 32);
    CHECK_INT(riscv_place_offset(6, 4), 8);
    CHECK_INT(riscv_place_offset(5, 0), 8);
}

/* A double constant is read as lw sym / lw sym+4 off one lui: on a 16-aligned pool a section placed
 * on its 8-byte alignment never puts the pair across 0x800, and a 4-byte placement does. */
static void test_double_pair_never_straddles(void)
{
    const uint32_t base = 0x48000000u;
    int word_placed_straddles = 0;
    for (size_t before = 0; before <= 8192; before += 4) {
        uint32_t honoured = base + (uint32_t)riscv_place_offset(before, 8);
        CHECK(!straddles(honoured));
        CHECK((honoured & 7u) == 0);
        if (straddles(base + (uint32_t)before)) word_placed_straddles = 1;
    }
    CHECK(word_placed_straddles);
}

int main(void)
{
    test_r32();
    test_call();
    test_absolute_pair();
    test_pcrel_pair();
    test_pcrel_lo12_without_hi20();
    test_hi20_ring_evicts_oldest();
    test_hints_and_refusals();
    test_width();
    test_branch();
    test_jal();
    test_rvc_branch();
    test_rvc_jump();
    test_branch_types_supported();
    test_float_abi_check();
    test_section_align();
    test_double_pair_never_straddles();
    return t_report("test_reloc_riscv");
}
