/*
 * DuneOS ELF relocator, RISC-V 32-bit: the arithmetic of one relocation.
 *
 * Pure C with no SDK header, so tests/host/test_reloc_riscv.c runs it on the build machine.
 * kernel/duneos_loader/src/loader.c owns the read of the relocation table, the symbol
 * address and the bounds check of the store; this file only patches the instruction word(s).
 */
#ifndef DUNEOS_LOADER_RELOC_RISCV_H
#define DUNEOS_LOADER_RELOC_RISCV_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* PCREL_LO12 names its PCREL_HI20 by that instruction's address; the pair is always within
 * one relocation section, so the ring is reset at the start of each. */
#define RISCV_HI20_CACHE 8

typedef struct { uint32_t loc; uint32_t target; } riscv_hi20_t;

typedef struct {
    riscv_hi20_t ring[RISCV_HI20_CACHE];
    int          count;
} riscv_reloc_ctx_t;

void riscv_reloc_ctx_reset(riscv_reloc_ctx_t *ctx);

/* Bytes a relocation of this type stores at r_offset (CALL patches auipc and jalr). */
uint32_t riscv_reloc_width(uint8_t type);

/* The compiler loads a double constant as lui + lw(sym) + lw(sym+4) and relies on the section's
 * alignment to keep both words in one 4 KiB window, so the loader places a section on its
 * sh_addralign. Every pool is RISCV_POOL_ALIGN aligned, which bounds what can be honoured. */
#define RISCV_POOL_ALIGN 16u

/* The alignment a section is placed on: sh_addralign when a power of two in [4, 16], 16 when
 * larger (a stronger request than the pool gives is clamped, not refused), 4 for 0, 1, 2 and a
 * non-power-of-two value below 16. */
uint32_t riscv_section_align(uint32_t sh_addralign);

/* `offset` rounded up to riscv_section_align(sh_addralign). */
size_t riscv_place_offset(size_t offset, uint32_t sh_addralign);

/* Patch `insn` (the word at the relocation, plus the next one for CALL) for a place at
 * runtime address `pc` that must reach `target` (S + A). Returns 0, -ENOTSUP for a type
 * the loader does not apply (the image is refused, LOADER-02), -ENOENT when a
 * PCREL_LO12 finds no PCREL_HI20 for the address it names, or -ERANGE when a BRANCH, JAL,
 * RVC_BRANCH or RVC_JUMP offset does not fit its field (or is odd). The branch types are
 * read and written bytewise: they sit at any 2-byte boundary. */
int riscv_reloc_apply(riscv_reloc_ctx_t *ctx, uint32_t *insn, uint32_t pc,
                      uint32_t target, uint8_t type);

/* e_flags bits of an ET_REL image that decide whether its calls and the kernel's agree. */
#define RISCV_EF_FLOAT_ABI_MASK    0x6u
#define RISCV_EF_FLOAT_ABI_SOFT    0x0u
#define RISCV_EF_FLOAT_ABI_SINGLE  0x2u
#define RISCV_EF_FLOAT_ABI_DOUBLE  0x4u
#define RISCV_EF_FLOAT_ABI_QUAD    0x6u
#define RISCV_EF_RVE               0x8u

/* The float-ABI and RVE bits this kernel was compiled with. */
uint32_t riscv_kernel_elf_flags(void);

/* "soft", "single", "double" or "quad": the name of the float ABI in `e_flags`. */
const char *riscv_float_abi_name(uint32_t e_flags);

/* 0 when the image's float-ABI and RVE bits equal the kernel's, -ENOTSUP otherwise: a float
 * passed in a register by one side is read from an integer register by the other. */
int riscv_elf_abi_check(uint32_t image_flags, uint32_t kernel_flags);

/* True for the types riscv_reloc_apply handles, the linker hints NONE/RELAX/ALIGN included. */
bool riscv_reloc_supported(uint8_t type);

#endif
