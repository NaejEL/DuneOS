/*
 * DuneOS ELF relocator, RISC-V 32-bit (RELA, ET_REL).
 *
 * Instruction encodings patched:
 *   U-type  (lui/auipc)  : bits[31:12] = imm[31:12]
 *   I-type  (addi, lw...): bits[31:20] = imm[11:0]
 *   S-type  (sw, sb...)  : bits[31:25] = imm[11:5], bits[11:7] = imm[4:0]
 *   CALL    (auipc+jalr) : two consecutive U+I words
 *   B, J    (branch, jal): 32-bit words, possibly only 2-byte aligned
 *   CB, CJ  (c.beqz/c.bnez, c.j/c.jal): 16-bit words
 *
 * Reference: RISC-V ELF psABI specification.
 */

#include "loader_reloc_riscv.h"

#include <errno.h>

#include "duneos/elf.h"

#define RISCV_CALL_BYTES   8u
#define RISCV_WORD_BYTES   4u
#define RISCV_HALF_BYTES   2u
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

static uint32_t get32(const uint32_t *p)
{
    const uint8_t *b = (const uint8_t *)p;
    return (uint32_t)b[0] | (uint32_t)b[1] << 8 | (uint32_t)b[2] << 16 | (uint32_t)b[3] << 24;
}

static void put32(uint32_t *p, uint32_t v)
{
    uint8_t *b = (uint8_t *)p;
    b[0] = (uint8_t)v; b[1] = (uint8_t)(v >> 8); b[2] = (uint8_t)(v >> 16); b[3] = (uint8_t)(v >> 24);
}

static uint32_t get16(const uint32_t *p)
{
    const uint8_t *b = (const uint8_t *)p;
    return (uint32_t)b[0] | (uint32_t)b[1] << 8;
}

static void put16(uint32_t *p, uint32_t v)
{
    uint8_t *b = (uint8_t *)p;
    b[0] = (uint8_t)v; b[1] = (uint8_t)(v >> 8);
}

/* An even offset inside [lo, hi], or -ERANGE. */
static int offset_in_range(int32_t offset, int32_t lo, int32_t hi)
{
    return (offset & 1) || offset < lo || offset > hi ? -ERANGE : 0;
}

static int patch_branch(uint32_t *insn, int32_t off)
{
    if (offset_in_range(off, -4096, 4094)) return -ERANGE;
    uint32_t u = (uint32_t)off;
    uint32_t w = get32(insn) & 0x01FFF07FU;
    w |= ((u >> 12) & 1u) << 31 | ((u >> 5) & 0x3Fu) << 25
       | ((u >> 1) & 0xFu) << 8 | ((u >> 11) & 1u) << 7;
    put32(insn, w);
    return 0;
}

static int patch_jal(uint32_t *insn, int32_t off)
{
    if (offset_in_range(off, -(1 << 20), (1 << 20) - 2)) return -ERANGE;
    uint32_t u = (uint32_t)off;
    uint32_t w = get32(insn) & 0x00000FFFU;
    w |= ((u >> 20) & 1u) << 31 | ((u >> 1) & 0x3FFu) << 21
       | ((u >> 11) & 1u) << 20 | ((u >> 12) & 0xFFu) << 12;
    put32(insn, w);
    return 0;
}

static int patch_rvc_branch(uint32_t *insn, int32_t off)
{
    if (offset_in_range(off, -256, 254)) return -ERANGE;
    uint32_t u = (uint32_t)off;
    uint32_t w = get16(insn) & 0xE383U;
    w |= ((u >> 8) & 1u) << 12 | ((u >> 3) & 3u) << 10 | ((u >> 6) & 3u) << 5
       | ((u >> 1) & 3u) << 3 | ((u >> 5) & 1u) << 2;
    put16(insn, w);
    return 0;
}

static int patch_rvc_jump(uint32_t *insn, int32_t off)
{
    if (offset_in_range(off, -2048, 2046)) return -ERANGE;
    uint32_t u = (uint32_t)off;
    uint32_t w = get16(insn) & 0xE003U;
    w |= ((u >> 11) & 1u) << 12 | ((u >> 4) & 1u) << 11 | ((u >> 8) & 3u) << 9
       | ((u >> 10) & 1u) << 8 | ((u >> 6) & 1u) << 7 | ((u >> 7) & 1u) << 6
       | ((u >> 1) & 7u) << 3 | ((u >> 5) & 1u) << 2;
    put16(insn, w);
    return 0;
}

bool riscv_reloc_supported(uint8_t type)
{
    switch (type) {
    case R_RISCV_BRANCH:
    case R_RISCV_JAL:
    case R_RISCV_RVC_BRANCH:
    case R_RISCV_RVC_JUMP:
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

uint32_t riscv_section_align(uint32_t a)
{
    if (a < 4u) return 4u;
    if (a > RISCV_POOL_ALIGN) return RISCV_POOL_ALIGN;
    return (a & (a - 1u)) ? 4u : a;
}

size_t riscv_place_offset(size_t offset, uint32_t sh_addralign)
{
    size_t a = riscv_section_align(sh_addralign);
    return (offset + a - 1u) & ~(a - 1u);
}

uint32_t riscv_reloc_width(uint8_t type)
{
    if (type == R_RISCV_CALL || type == R_RISCV_CALL_PLT) return RISCV_CALL_BYTES;
    if (type == R_RISCV_RVC_BRANCH || type == R_RISCV_RVC_JUMP) return RISCV_HALF_BYTES;
    return RISCV_WORD_BYTES;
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

    case R_RISCV_BRANCH:     return patch_branch(insn, (int32_t)(target - pc));
    case R_RISCV_JAL:        return patch_jal(insn, (int32_t)(target - pc));
    case R_RISCV_RVC_BRANCH: return patch_rvc_branch(insn, (int32_t)(target - pc));
    case R_RISCV_RVC_JUMP:   return patch_rvc_jump(insn, (int32_t)(target - pc));

    case R_RISCV_NONE:
    case R_RISCV_RELAX:
    case R_RISCV_ALIGN:
        return 0;

    default:
        return -ENOTSUP;
    }
}

uint32_t riscv_kernel_elf_flags(void)
{
    uint32_t flags = 0;
#if defined(__riscv_float_abi_double)
    flags |= RISCV_EF_FLOAT_ABI_DOUBLE;
#elif defined(__riscv_float_abi_single)
    flags |= RISCV_EF_FLOAT_ABI_SINGLE;
#endif
#if defined(__riscv_32e)
    flags |= RISCV_EF_RVE;
#endif
    return flags;
}

const char *riscv_float_abi_name(uint32_t e_flags)
{
    switch (e_flags & RISCV_EF_FLOAT_ABI_MASK) {
    case RISCV_EF_FLOAT_ABI_SINGLE: return "single";
    case RISCV_EF_FLOAT_ABI_DOUBLE: return "double";
    case RISCV_EF_FLOAT_ABI_QUAD:   return "quad";
    default:                        return "soft";
    }
}

int riscv_elf_abi_check(uint32_t image_flags, uint32_t kernel_flags)
{
    const uint32_t mask = RISCV_EF_FLOAT_ABI_MASK | RISCV_EF_RVE;
    return (image_flags & mask) == (kernel_flags & mask) ? 0 : -ENOTSUP;
}
