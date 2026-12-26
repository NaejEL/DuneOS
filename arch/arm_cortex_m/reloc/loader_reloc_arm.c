#include "loader_reloc_arm.h"

#include <errno.h>

#define NOP_W 0x8000F3AFu    /* both halfwords, the first in the low half */

static uint32_t get32(const uint8_t *p)
{
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

static void put32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
    p[2] = (uint8_t)(v >> 16);
    p[3] = (uint8_t)(v >> 24);
}

static int32_t sext(uint32_t v, unsigned bits)
{
    return (int32_t)(v << (32u - bits)) >> (32u - bits);
}

/* B.W and BL (encoding T4): S imm10 : J1 J2 imm11, the offset in halfwords; I = NOT(J XOR S). */
static int32_t branch_get(uint32_t insn)
{
    uint32_t hi = insn & 0xFFFFu, lo = insn >> 16;
    uint32_t s = (hi >> 10) & 1u, i1 = ~((lo >> 13) ^ s) & 1u, i2 = ~((lo >> 11) ^ s) & 1u;
    return sext(s << 24 | i1 << 23 | i2 << 22 | (hi & 0x3FFu) << 12 | (lo & 0x7FFu) << 1, 25);
}

static uint32_t branch_put(uint32_t insn, int32_t offset)
{
    uint32_t v = (uint32_t)offset, s = (v >> 24) & 1u;
    uint32_t j1 = (~(v >> 23) ^ s) & 1u, j2 = (~(v >> 22) ^ s) & 1u;
    uint32_t hi = (insn & 0xF800u) | s << 10 | ((v >> 12) & 0x3FFu);
    uint32_t lo = ((insn >> 16) & 0xD000u) | j1 << 13 | j2 << 11 | ((v >> 1) & 0x7FFu);
    return lo << 16 | hi;
}

/* MOVW and MOVT (T3): imm4 : i : imm3 : imm8. */
static uint32_t mov_get(uint32_t insn)
{
    return (insn & 0xFu) << 12 | ((insn >> 10) & 1u) << 11 | ((insn >> 28) & 7u) << 8 | ((insn >> 16) & 0xFFu);
}

static uint32_t mov_put(uint32_t insn, uint32_t imm)
{
    return (insn & ~0x70FF040Fu) | (imm >> 12 & 0xFu) | (imm >> 11 & 1u) << 10 | (imm >> 8 & 7u) << 28
           | (imm & 0xFFu) << 16;
}

uint32_t arm_reloc_width(uint8_t type)
{
    return type == R_ARM_NONE || type == R_ARM_V4BX ? 0u : 4u;
}

int arm_reloc_apply(uint8_t *place, uint32_t pc, uint32_t sym, uint8_t type)
{
    if (arm_reloc_width(type) == 0u) return 0;
    uint32_t old = get32(place);
    switch (type) {
    case R_ARM_ABS32:
    case R_ARM_TARGET1:
        put32(place, sym + old);
        return 0;
    case R_ARM_REL32:
        put32(place, sym + old - pc);
        return 0;
    case R_ARM_THM_MOVW_ABS_NC:
        put32(place, mov_put(old, (sym + (uint32_t)sext(mov_get(old), 16)) & 0xFFFFu));
        return 0;
    case R_ARM_THM_MOVT_ABS:
        put32(place, mov_put(old, (sym + (uint32_t)sext(mov_get(old), 16)) >> 16));
        return 0;
    case R_ARM_THM_CALL:
    case R_ARM_THM_JUMP24: {
        /* AAELF32: a call to an undefined weak symbol goes on to the next instruction. */
        if (sym == 0u) {
            put32(place, NOP_W);
            return 0;
        }
        int32_t offset = (int32_t)((sym & ~1u) + (uint32_t)branch_get(old) - pc);
        if (offset < -(1 << 24) || offset >= (1 << 24)) return -ERANGE;
        put32(place, branch_put(old, offset));
        return 0;
    }
    default:
        return -ENOTSUP;
    }
}

uint32_t arm_veneer_assign(elf32_sym_t *symtab, int symcount)
{
    uint32_t n = 0;
    for (int i = 1; i < symcount; i++)
        if (symtab[i].st_shndx == SHN_UNDEF) symtab[i].st_size = ++n;
    return n;
}

void arm_veneer_write(uint8_t *at, uint32_t target)
{
    put32(at, 0xF000F8DFu);
    put32(at + 4, target);
}

size_t arm_place_offset(size_t offset, uint32_t sh_addralign)
{
    size_t align = sh_addralign < 4u ? 4u : sh_addralign > ARM_POOL_ALIGN ? ARM_POOL_ALIGN : sh_addralign;
    return (offset + align - 1u) & ~(align - 1u);
}
