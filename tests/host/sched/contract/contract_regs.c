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
