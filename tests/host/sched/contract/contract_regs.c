/*
 * contract_regs.c — contract_regs_round(seed): fills the callee-saved registers (and the floating-point ones
 * s16-s31 where the target has them) with values derived from `seed`, calls contract_switch_point(), and
 * returns how many registers came back different.
 */
#include "contract.h"

#if defined(__arm__) && defined(__ARM_ARCH_8M_MAIN__)

#ifdef __ARM_FP
#define FP_SAVE   "vpush {s16-s31}\n"
#define FP_FILL(n) "add r1, r0, #" #n "\n vmov s" #n ", r1\n"
#define FP_CHECK(n) "vmov r3, s" #n "\n add r2, r1, #" #n "\n cmp r3, r2\n it ne\n addne r0, r0, #1\n"
#define FP_RESTORE "vpop {s16-s31}\n"
#else
#define FP_SAVE
#define FP_FILL(n)
#define FP_CHECK(n)
#define FP_RESTORE
#endif

#define CHK(r, k) "add r2, r1, #" #k "\n cmp " #r ", r2\n it ne\n addne r0, r0, #1\n"

__asm__(
    ".syntax unified\n"
    ".thumb\n"
    ".section .text.contract_regs_round,\"ax\",%progbits\n"
    ".global contract_regs_round\n"
    ".type contract_regs_round, %function\n"
    ".thumb_func\n"
    "contract_regs_round:\n"
    "push {r4-r11, lr}\n"
    FP_SAVE
    "mrs r1, psplim\n"
    "push {r0, r1}\n"
    "add r4, r0, #1\n add r5, r0, #2\n add r6, r0, #3\n add r7, r0, #4\n"
    "add r8, r0, #5\n add r9, r0, #6\n add r10, r0, #7\n add r11, r0, #8\n"
    FP_FILL(16) FP_FILL(17) FP_FILL(18) FP_FILL(19) FP_FILL(20) FP_FILL(21) FP_FILL(22) FP_FILL(23)
    FP_FILL(24) FP_FILL(25) FP_FILL(26) FP_FILL(27) FP_FILL(28) FP_FILL(29) FP_FILL(30) FP_FILL(31)
    "bl contract_switch_point\n"
    "ldr r1, [sp]\n"
    "mov r0, #0\n"
    CHK(r4, 1) CHK(r5, 2) CHK(r6, 3) CHK(r7, 4) CHK(r8, 5) CHK(r9, 6) CHK(r10, 7) CHK(r11, 8)
    FP_CHECK(16) FP_CHECK(17) FP_CHECK(18) FP_CHECK(19) FP_CHECK(20) FP_CHECK(21) FP_CHECK(22) FP_CHECK(23)
    FP_CHECK(24) FP_CHECK(25) FP_CHECK(26) FP_CHECK(27) FP_CHECK(28) FP_CHECK(29) FP_CHECK(30) FP_CHECK(31)
    "ldr r1, [sp, #4]\n"
    "mrs r2, psplim\n"
    "cmp r1, r2\n"
    "it ne\n"
    "addne r0, r0, #1\n"
    /* The limit also has to be the task's own: below its stack pointer and within its 8 KB, never the zero that
     * a restore which forgot it leaves behind. */
    "mov r3, sp\n"
    "sub r3, r3, r2\n"
    "cmp r3, #0x2000\n"
    "it hi\n"
    "addhi r0, r0, #1\n"
    "cmp r2, #0\n"
    "it eq\n"
    "addeq r0, r0, #1\n"
    "add sp, sp, #8\n"
    FP_RESTORE
    "pop {r4-r11, pc}\n"
    ".size contract_regs_round, .-contract_regs_round\n");

#elif defined(__riscv)

/* The second half holds the registers a call may change while it waits for a switch taken between two instructions. The
 * PMP zone must be the task's own: read-only, below the stack pointer and within its 8 KB. */
#define FILL(r, k)  "addi " #r ", a0, " #k "\n"
#define CHECK(r, k) "addi a2, a1, " #k "\n bne " #r ", a2, 9f\n"
#define HOLD(r, k)  "addi " #r ", s0, " #k "\n"
#define HELD(r, k)  "addi s1, s0, " #k "\n bne " #r ", s1, 9f\n"

__asm__(
    ".section .text.contract_regs_round,\"ax\"\n"
    ".global contract_regs_round\n"
    "contract_regs_round:\n"
    "addi sp, sp, -64\n"
    "sw ra, 60(sp)\n"
    "sw s0, 56(sp)\n"
    "sw s1, 52(sp)\n"
    "sw s2, 48(sp)\n"
    "sw s3, 44(sp)\n"
    "sw s4, 40(sp)\n"
    "sw s5, 36(sp)\n"
    "sw s6, 32(sp)\n"
    "sw s7, 28(sp)\n"
    "sw s8, 24(sp)\n"
    "sw s9, 20(sp)\n"
    "sw s10, 16(sp)\n"
    "sw s11, 12(sp)\n"
    "sw a0, 0(sp)\n"
    "csrr a1, pmpaddr0\n"
    "sw a1, 4(sp)\n"
    FILL(s0, 1) FILL(s1, 2) FILL(s2, 3) FILL(s3, 4) FILL(s4, 5) FILL(s5, 6)
    FILL(s6, 7) FILL(s7, 8) FILL(s8, 9) FILL(s9, 10) FILL(s10, 11) FILL(s11, 12)
    "call contract_switch_point\n"
    "lw a1, 0(sp)\n"
    CHECK(s0, 1) CHECK(s1, 2) CHECK(s2, 3) CHECK(s3, 4) CHECK(s4, 5) CHECK(s5, 6)
    CHECK(s6, 7) CHECK(s7, 8) CHECK(s8, 9) CHECK(s9, 10) CHECK(s10, 11) CHECK(s11, 12)
    "mv s0, a1\n"
    HOLD(t0, 20) HOLD(t1, 21) HOLD(t2, 22) HOLD(t3, 23) HOLD(t4, 24) HOLD(t5, 25) HOLD(t6, 26)
    HOLD(a1, 27) HOLD(a2, 28) HOLD(a3, 29) HOLD(a4, 30) HOLD(a5, 31) HOLD(a6, 32) HOLD(a7, 33)
    "li a0, 60\n"
    "1: addi a0, a0, -1\n"
    "bnez a0, 1b\n"
    HELD(t0, 20) HELD(t1, 21) HELD(t2, 22) HELD(t3, 23) HELD(t4, 24) HELD(t5, 25) HELD(t6, 26)
    HELD(a1, 27) HELD(a2, 28) HELD(a3, 29) HELD(a4, 30) HELD(a5, 31) HELD(a6, 32) HELD(a7, 33)
    "lw a1, 4(sp)\n"
    "csrr a2, pmpaddr0\n"
    "bne a1, a2, 9f\n"
    "slli a2, a2, 2\n"
    "sub a2, sp, a2\n"
    "li a3, 0x2000\n"
    "bgeu a2, a3, 9f\n"
    "li a0, 0\n"
    "j 8f\n"
    "9: li a0, 1\n"
    "8: lw ra, 60(sp)\n"
    "lw s0, 56(sp)\n"
    "lw s1, 52(sp)\n"
    "lw s2, 48(sp)\n"
    "lw s3, 44(sp)\n"
    "lw s4, 40(sp)\n"
    "lw s5, 36(sp)\n"
    "lw s6, 32(sp)\n"
    "lw s7, 28(sp)\n"
    "lw s8, 24(sp)\n"
    "lw s9, 20(sp)\n"
    "lw s10, 16(sp)\n"
    "lw s11, 12(sp)\n"
    "addi sp, sp, 64\n"
    "ret\n");

#else

__attribute__((noinline)) unsigned contract_regs_round(unsigned seed)
{
    volatile unsigned keep = seed;
    unsigned a[12];
    for (unsigned i = 0; i < 12u; i++) {
        a[i] = seed * 2654435761u + i;
    }
    __asm__ volatile("" : "+r"(a[0]), "+r"(a[1]), "+r"(a[2]), "+r"(a[3]), "+r"(a[4]), "+r"(a[5]));
    contract_switch_point();
    unsigned bad = 0;
    for (unsigned i = 0; i < 12u; i++) {
        bad += a[i] != keep * 2654435761u + i;
    }
    return bad;
}

#endif
