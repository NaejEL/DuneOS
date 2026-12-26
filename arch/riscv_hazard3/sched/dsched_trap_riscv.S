/*
 * dsched_trap_riscv.S — the traps of the RISC-V port. There is one interrupt level: a handler runs to its end with
 * mstatus.MIE clear, on the core's interrupt stack, and the switch is the last thing a trap does.
 */
#include "dsched_riscv.h"

    .section .text.dsched_riscv_vectors, "ax"
    .balign 64
    .option push
    .option norvc
    .global dsched_riscv_vectors
dsched_riscv_vectors:
    j       exception
    .rept 15
    j       interrupt
    .endr
    .option pop

interrupt:
    csrrw   sp, mscratch, sp
    sw      t0, DSCHED_RV_C_T0(sp)
    sw      t1, DSCHED_RV_C_T1(sp)
    csrr    t0, mscratch
    lw      t1, DSCHED_RV_C_LIMIT(sp)
    addi    t0, t0, -DSCHED_RV_FRAME
    bltu    t0, t1, overflow
    sw      ra, DSCHED_RV_F_RA(t0)
    sw      t2, DSCHED_RV_F_T2(t0)
    sw      t3, DSCHED_RV_F_T3(t0)
    sw      t4, DSCHED_RV_F_T4(t0)
    sw      t5, DSCHED_RV_F_T5(t0)
    sw      t6, DSCHED_RV_F_T6(t0)
    sw      a0, DSCHED_RV_F_A0+0(t0)
    sw      a1, DSCHED_RV_F_A0+4(t0)
    sw      a2, DSCHED_RV_F_A0+8(t0)
    sw      a3, DSCHED_RV_F_A0+12(t0)
    sw      a4, DSCHED_RV_F_A0+16(t0)
    sw      a5, DSCHED_RV_F_A0+20(t0)
    sw      a6, DSCHED_RV_F_A0+24(t0)
    sw      a7, DSCHED_RV_F_A0+28(t0)
    sw      s0, DSCHED_RV_F_S0+0(t0)
    sw      s1, DSCHED_RV_F_S0+4(t0)
    sw      t1, DSCHED_RV_F_LIMIT(t0)
    lw      a0, DSCHED_RV_C_T0(sp)
    lw      a1, DSCHED_RV_C_T1(sp)
    csrr    a2, mepc
    csrr    a3, mstatus
    sw      a0, DSCHED_RV_F_T0(t0)
    sw      a1, DSCHED_RV_F_T1(t0)
    sw      a2, DSCHED_RV_F_MEPC(t0)
    sw      a3, DSCHED_RV_F_MSTATUS(t0)
    mv      s0, sp
    mv      s1, t0
    lw      sp, DSCHED_RV_C_IRQ_SP(s0)
    bnez    sp, 1f
    mv      sp, s1
1:  csrw    mscratch, zero
    call    dsched_riscv_dispatch
    beqz    a0, restore

    sw      s2, DSCHED_RV_F_S0+8(s1)
    sw      s3, DSCHED_RV_F_S0+12(s1)
    sw      s4, DSCHED_RV_F_S0+16(s1)
    sw      s5, DSCHED_RV_F_S0+20(s1)
    sw      s6, DSCHED_RV_F_S0+24(s1)
    sw      s7, DSCHED_RV_F_S0+28(s1)
    sw      s8, DSCHED_RV_F_S0+32(s1)
    sw      s9, DSCHED_RV_F_S0+36(s1)
    sw      s10, DSCHED_RV_F_S0+40(s1)
    sw      s11, DSCHED_RV_F_S0+44(s1)
    mv      a0, s1
switch:
    call    dsched_switch
    mv      s1, a0
load:
    lw      s2, DSCHED_RV_F_S0+8(s1)
    lw      s3, DSCHED_RV_F_S0+12(s1)
    lw      s4, DSCHED_RV_F_S0+16(s1)
    lw      s5, DSCHED_RV_F_S0+20(s1)
    lw      s6, DSCHED_RV_F_S0+24(s1)
    lw      s7, DSCHED_RV_F_S0+28(s1)
    lw      s8, DSCHED_RV_F_S0+32(s1)
    lw      s9, DSCHED_RV_F_S0+36(s1)
    lw      s10, DSCHED_RV_F_S0+40(s1)
    lw      s11, DSCHED_RV_F_S0+44(s1)
    lw      t1, DSCHED_RV_F_LIMIT(s1)
    sw      t1, DSCHED_RV_C_LIMIT(s0)
    addi    t1, t1, -DSCHED_RV_GUARD
    srli    t1, t1, 2
    ori     t1, t1, (DSCHED_RV_GUARD / 8) - 1
    csrw    pmpaddr0, t1

restore:
    csrw    mscratch, s0
    mv      sp, s1
    lw      a2, DSCHED_RV_F_MEPC(sp)
    lw      a3, DSCHED_RV_F_MSTATUS(sp)
    csrw    mepc, a2
    csrw    mstatus, a3
    lw      ra, DSCHED_RV_F_RA(sp)
    lw      t0, DSCHED_RV_F_T0(sp)
    lw      t1, DSCHED_RV_F_T1(sp)
    lw      t2, DSCHED_RV_F_T2(sp)
    lw      t3, DSCHED_RV_F_T3(sp)
    lw      t4, DSCHED_RV_F_T4(sp)
    lw      t5, DSCHED_RV_F_T5(sp)
    lw      t6, DSCHED_RV_F_T6(sp)
    lw      a0, DSCHED_RV_F_A0+0(sp)
    lw      a1, DSCHED_RV_F_A0+4(sp)
    lw      a2, DSCHED_RV_F_A0+8(sp)
    lw      a3, DSCHED_RV_F_A0+12(sp)
    lw      a4, DSCHED_RV_F_A0+16(sp)
    lw      a5, DSCHED_RV_F_A0+20(sp)
    lw      a6, DSCHED_RV_F_A0+24(sp)
    lw      a7, DSCHED_RV_F_A0+28(sp)
    lw      s0, DSCHED_RV_F_S0+0(sp)
    lw      s1, DSCHED_RV_F_S0+4(sp)
    addi    sp, sp, DSCHED_RV_FRAME
    mret

/* The task has no room for its frame, or wrote into its guard: it is not saved and never runs again. What interrupted
 * it is still pending and is taken after the switch. */
overflow:
    mv      s0, sp
    lw      sp, DSCHED_RV_C_IRQ_SP(s0)
    csrw    mscratch, zero
    call    dsched_stack_fault
    li      a0, 0
    j       switch

/* mtval is always 0 on Hazard3, so a write into the guard is told by its cause and by the stack pointer. With
 * interrupts masked the task may hold the scheduler's lock: that is fatal. */
exception:
    csrrw   sp, mscratch, sp
    beqz    sp, 2f
    sw      t0, DSCHED_RV_C_T0(sp)
    sw      t1, DSCHED_RV_C_T1(sp)
    csrr    t0, mcause
    addi    t0, t0, -7
    bnez    t0, 1f
    csrr    t0, mstatus
    andi    t0, t0, 0x80
    beqz    t0, 1f
    csrr    t0, mscratch
    lw      t1, DSCHED_RV_C_LIMIT(sp)
    beqz    t1, 1f
    addi    t1, t1, DSCHED_RV_PUSH_MAX
    bltu    t0, t1, overflow
1:  lw      t0, DSCHED_RV_C_T0(sp)
    lw      t1, DSCHED_RV_C_T1(sp)
2:  csrrw   sp, mscratch, sp
    j       dsched_riscv_fatal

/* void dsched_riscv_enter(dsched_riscv_cpu_t *cpu, void *frame): the first task of a core. */
    .global dsched_riscv_enter
dsched_riscv_enter:
    mv      s0, a0
    mv      s1, a1
    j       load
