#include "duneos/reloc_slot0.h"

#include <errno.h>
#include "duneos/klog.h"

#define TAG "duneos/loader"

/* Apply R_XTENSA_SLOT0_OP to a loaded instruction word.
 *
 * The only SLOT0_OP case we see for a simple call through a literal pool is
 * L32R (opcode 0x1), which loads a 32-bit value from a PC-relative address.
 *
 * L32R encoding (24-bit, little-endian):
 *   byte[0] = (dest_reg << 4) | 0x1
 *   byte[1] = imm16[7:0]
 *   byte[2] = imm16[15:8]
 *
 * The 16-bit signed offset encodes: target = ((PC+3) & ~3) + imm16 * 4
 * So:  imm16 = (S + A - ((PC + 3) & ~3)) / 4
 */
int duneos_reloc_slot0_op(uint8_t *insn_ptr, uint32_t insn_pc, uint32_t target_addr)
{
    uint8_t  opcode = insn_ptr[0] & 0x0F;
    int32_t  offset;

    switch (opcode) {

    case 0x1: {
        /* L32R: 16-bit signed offset in bytes[2:1], in units of 4 bytes from
         * the next 4-byte-aligned PC.  offset = (target - aligned_PC) / 4  */
        uint32_t aligned_pc = (insn_pc + 3) & ~3u;
        offset = ((int32_t)target_addr - (int32_t)aligned_pc) / 4;
        if ((offset * 4) != ((int32_t)target_addr - (int32_t)aligned_pc)) {
            klog_e(TAG, "L32R target not aligned: 0x%08lx", (unsigned long)target_addr);
            return -EINVAL;
        }
        if (offset < -32768 || offset > 32767) {
            klog_e(TAG, "L32R offset out of 16-bit range: %ld", (long)offset);
            return -EINVAL;
        }
        insn_ptr[1] = (uint8_t)(offset & 0xFF);
        insn_ptr[2] = (uint8_t)((offset >> 8) & 0xFF);
        break;
    }

    case 0x5: {
        /* CALL0/4/8/12: 18-bit signed word-offset in bits[23:6].
         * EA = ((PC+4) & ~3) + SE18 * 4  */
        uint32_t aligned_pc = (insn_pc + 4) & ~3u;
        offset = ((int32_t)target_addr - (int32_t)aligned_pc) >> 2;
        if (offset < -(1<<17) || offset > (1<<17)-1) {
            klog_e(TAG, "CALL offset out of 18-bit range at PC=0x%08lx target=0x%08lx (%ld words) — load aborted",
                   (unsigned long)insn_pc, (unsigned long)target_addr, (long)offset);
            return -EINVAL;
        }
        insn_ptr[0] = (insn_ptr[0] & 0x3F) | ((uint8_t)(offset & 0x3) << 6);
        insn_ptr[1] = (uint8_t)((offset >>  2) & 0xFF);
        insn_ptr[2] = (uint8_t)((offset >> 10) & 0xFF);
        break;
    }

    case 0x6: {
        /* op0=6 covers three distinct branch sub-formats, distinguished by
         * bits[5:4] of byte[0] (= op1[1:0]):
         *
         *  0x00  J (RI16/CALL format): bits[23:6] = 18-bit signed byte-offset.
         *        n=0 is always in bits[5:4]; bits[7:6] carry offset[1:0].
         *
         *  0x10  BRI12 (BEQZ/BNEZ/BLTZ/BGEZ, op1 ∈ {1,5,9,D}): 12-bit offset.
         *        bits[23:12] = imm12, bits[11:8] = s (register).
         *        byte[1] = {imm12[3:0], s[3:0]}; byte[2] = imm12[11:4].
         *
         *  0x20  BRI8 (BEQI/BNEI/BLTI/BGEI, op1 ∈ {2,6,A,E}): 8-bit offset.
         *        bits[23:16] = imm8, bits[15:8] = {b4const, s} (both preserved).
         *        Only byte[2] is updated; byte[1] is left intact. */
        offset = (int32_t)target_addr - (int32_t)(insn_pc + 4);
        uint8_t bits54 = insn_ptr[0] & 0x30;

        if (bits54 == 0x00 && offset >= -(1<<17) && offset <= (1<<17)-1) {
            /* J: 18-bit byte-offset in bits[23:6] */
            insn_ptr[0] = (insn_ptr[0] & 0x3F) | ((uint8_t)(offset & 0x3) << 6);
            insn_ptr[1] = (uint8_t)((offset >>  2) & 0xFF);
            insn_ptr[2] = (uint8_t)((offset >> 10) & 0xFF);
        } else if (bits54 == 0x10 && offset >= -2048 && offset <= 2047) {
            /* BRI12: imm12 split across byte[1][7:4] and byte[2]; register preserved. */
            insn_ptr[1] = (insn_ptr[1] & 0x0F) | ((uint8_t)(offset & 0x0F) << 4);
            insn_ptr[2] = (uint8_t)((offset >> 4) & 0xFF);
        } else if (bits54 == 0x20 && offset >= -128 && offset <= 127) {
            /* BRI8: imm8 in byte[2] only; byte[1] (b4const + register) unchanged. */
            insn_ptr[2] = (uint8_t)(int8_t)offset;
        } else {
            klog_d(TAG, "SLOT0_OP opcode 6: unhandled (bits54=0x%02x offset=%ld) at %p",
                   bits54, (long)offset, insn_ptr);
        }
        break;
    }

    case 0x7: {
        /* B format: BEQ/BNE/BLT/BGE/etc., 8-bit signed byte-offset in byte[2].
         * EA = PC + 4 + offset  */
        offset = (int32_t)target_addr - (int32_t)(insn_pc + 4);
        if (offset < -128 || offset > 127) {
            klog_d(TAG, "B-format offset out of 8-bit range at %p (%ld)", insn_ptr, (long)offset);
            break;
        }
        insn_ptr[2] = (uint8_t)(int8_t)offset;
        break;
    }

    case 0x8: case 0x9: case 0xa: case 0xb:
    case 0xc: case 0xd: case 0xe: case 0xf:
        /* Narrow (16-bit) instructions — SLOT0_OP unexpected here; skip. */
        break;

    default:
        klog_d(TAG, "SLOT0_OP: unhandled opcode 0x%x at %p — skipping", opcode, insn_ptr);
        break;
    }

    return 0;
}
