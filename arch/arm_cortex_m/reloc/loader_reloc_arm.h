#pragma once
/*
 * Relocations of a Thumb-2 ET_REL app (AAELF32, REL: the addend is in the place itself).
 * Pure: no kernel header, tests/host/test_reloc_arm.c drives it.
 */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "duneos/elf.h"

#define ARM_VENEER_BYTES 8u
#define ARM_POOL_ALIGN   16u

/* Bytes a type patches, 0 for one that patches nothing. */
uint32_t arm_reloc_width(uint8_t type);

/*
 * `place` is written, `pc` its run address, `sym` the symbol's address (bit 0 set for a Thumb function), 0 for
 * an undefined weak one. 0, -ERANGE when a branch cannot reach `sym` (use a veneer), -ENOTSUP for a type this
 * loader does not apply.
 */
int arm_reloc_apply(uint8_t *place, uint32_t pc, uint32_t sym, uint8_t type);

/* Numbers the undefined symbols 1.. in their st_size, which an undefined symbol does not use, and returns how
 * many there are: the kernel is out of a branch's reach, so each may need a veneer. */
uint32_t arm_veneer_assign(elf32_sym_t *symtab, int symcount);

/* `ldr pc, =target` at `at`, 4-byte aligned. */
void arm_veneer_write(uint8_t *at, uint32_t target);

/* The next offset at or after `offset` with the section's alignment, between 4 and ARM_POOL_ALIGN. */
size_t arm_place_offset(size_t offset, uint32_t sh_addralign);
