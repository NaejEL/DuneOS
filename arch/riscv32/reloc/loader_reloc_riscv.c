/*
 * DuneOS ELF relocator, RISC-V 32-bit (RELA, ET_REL).
 *
 * Instruction encodings patched:
 *   U-type  (lui/auipc)  : bits[31:12] = imm[31:12]
 *   I-type  (addi, lw...): bits[31:20] = imm[11:0]
 *   S-type  (sw, sb...)  : bits[31:25] = imm[11:5], bits[11:7] = imm[4:0]
 *   CALL    (auipc+jalr) : two consecutive U+I words
 *
 * Reference: RISC-V ELF psABI specification.
 */

#include "loader_reloc_riscv.h"

#include <errno.h>

#include "duneos/elf.h"

#define RISCV_CALL_WIDTH   8u
#define RISCV_WORD_WIDTH   4u
#define RISCV_LO12_ROUND   0x800
#define RISCV_HI_SHIFT     12

void riscv_reloc_ctx_reset(riscv_reloc_ctx_t *ctx)
{
    ctx->count = 0;
}

static void hi20_put(riscv_reloc_ctx_t *ctx, uint32_t loc, uint32_t target)
{
    ctx->ring[ctx->count % RISCV_HI20_CACHE] = (riscv_hi20_t){loc, target};
    ctx->count++;
}

static bool hi20_get(const riscv_reloc_ctx_t *ctx, uint32_t loc, uint32_t *out_target)
{
    int n = ctx->count < RISCV_HI20_CACHE ? ctx->count : RISCV_HI20_CACHE;
    /* Most recent first: a LO12 follows its HI20 in relocation order. */
    for (int i = 0; i < n; i++) {
        int idx = (ctx->count - 1 - i + RISCV_HI20_CACHE) % RISCV_HI20_CACHE;
        if (ctx->ring[idx].loc == loc) {
            *out_target = ctx->ring[idx].target;
            return true;
        }
    }
    return false;
}

/* Split a signed offset into (hi20, lo12) with lo12 in [-2048, 2047]; the +0x800 undoes the
 * sign extension of lo12 when the two are added back. */
static void riscv_split(int32_t offset, int32_t *hi20, int32_t *lo12)
{
    *hi20 = (int32_t)(((uint32_t)offset + RISCV_LO12_ROUND) >> RISCV_HI_SHIFT);
    *lo12 = (int32_t)((uint32_t)offset - ((uint32_t)*hi20 << RISCV_HI_SHIFT));
}

static void patch_utype(uint32_t *insn, int32_t hi20)
{
    *insn = (*insn & 0x00000FFFU) | ((uint32_t)(hi20 & 0xFFFFF) << 12);
}

static void patch_itype(uint32_t *insn, int32_t lo12)
{
    *insn = (*insn & 0x000FFFFFU) | ((uint32_t)(lo12 & 0xFFF) << 20);
}

static void patch_stype(uint32_t *insn, int32_t lo12)
{
    *insn = (*insn & 0x01FFF07FU)
          | ((uint32_t)(lo12 & 0x1F) << 7)
          | ((uint32_t)((lo12 >> 5) & 0x7F) << 25);
}

bool riscv_reloc_supported(uint8_t type)
{
    switch (type) {
    case R_RISCV_NONE:
    case R_RISCV_32:
    case R_RISCV_CALL:
    case R_RISCV_CALL_PLT:
    case R_RISCV_PCREL_HI20:
    case R_RISCV_PCREL_LO12_I:
    case R_RISCV_PCREL_LO12_S:
    case R_RISCV_HI20:
    case R_RISCV_LO12_I:
    case R_RISCV_LO12_S:
    case R_RISCV_RELAX:
    case R_RISCV_ALIGN:
        return true;
    default:
        return false;
    }
}

uint32_t riscv_reloc_width(uint8_t type)
{
    return (type == R_RISCV_CALL || type == R_RISCV_CALL_PLT) ? RISCV_CALL_WIDTH
                                                              : RISCV_WORD_WIDTH;
}

int riscv_reloc_apply(riscv_reloc_ctx_t *ctx, uint32_t *insn, uint32_t pc,
                      uint32_t target, uint8_t type)
{
    int32_t hi20, lo12, offset;
    uint32_t hi_target;

    switch (type) {

    case R_RISCV_32:
        *insn = target;
        return 0;

    case R_RISCV_CALL:
    case R_RISCV_CALL_PLT:
        if (!target) return 0;  /* unresolved external: refused earlier by the import check */
        offset = (int32_t)(target - pc);
        riscv_split(offset, &hi20, &lo12);
        patch_utype(insn,     hi20);
        patch_itype(insn + 1, lo12);
        return 0;

    case R_RISCV_PCREL_HI20:
        if (!target) return 0;
        offset = (int32_t)(target - pc);
        riscv_split(offset, &hi20, &lo12);
        patch_utype(insn, hi20);
        hi20_put(ctx, pc, target);
        return 0;

    case R_RISCV_PCREL_LO12_I:
    case R_RISCV_PCREL_LO12_S:
        /* `target` is the runtime address of the paired auipc (r_addend is 0 here). */
        if (!hi20_get(ctx, target, &hi_target)) return -ENOENT;
        offset = (int32_t)(hi_target - target);
        riscv_split(offset, &hi20, &lo12);
        if (type == R_RISCV_PCREL_LO12_I) patch_itype(insn, lo12);
        else                              patch_stype(insn, lo12);
        return 0;

    case R_RISCV_HI20:
        riscv_split((int32_t)target, &hi20, &lo12);
        patch_utype(insn, hi20);
        return 0;

    case R_RISCV_LO12_I:
        riscv_split((int32_t)target, &hi20, &lo12);
        patch_itype(insn, lo12);
        return 0;

    case R_RISCV_LO12_S:
        riscv_split((int32_t)target, &hi20, &lo12);
        patch_stype(insn, lo12);
        return 0;

    case R_RISCV_NONE:
    case R_RISCV_RELAX:
    case R_RISCV_ALIGN:
        return 0;

    default:
        return -ENOTSUP;
    }
}
