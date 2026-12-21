#pragma once

#include <stdint.h>

/* Patches the instruction at insn_ptr (already in RAM, byte-addressable) for an
 * R_XTENSA_SLOT0_OP whose instruction sits at insn_pc and whose target is target_addr.
 * Returns 0, or -EINVAL when the target is out of range or misaligned. */
int duneos_reloc_slot0_op(uint8_t *insn_ptr, uint32_t insn_pc, uint32_t target_addr);
