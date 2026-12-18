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

/* Patch `insn` (the word at the relocation, plus the next one for CALL) for a place at
 * runtime address `pc` that must reach `target` (S + A). Returns 0, -ENOTSUP for a type
 * the loader does not apply (the image is refused, LOADER-02), or -ENOENT when a
 * PCREL_LO12 finds no PCREL_HI20 for the address it names. */
int riscv_reloc_apply(riscv_reloc_ctx_t *ctx, uint32_t *insn, uint32_t pc,
                      uint32_t target, uint8_t type);

/* True for the types riscv_reloc_apply handles, the linker hints NONE/RELAX/ALIGN included. */
bool riscv_reloc_supported(uint8_t type);

#endif
