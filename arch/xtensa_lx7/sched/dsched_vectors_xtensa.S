/*
 * dsched_vectors_xtensa.S — the vectors of the Xtensa port, the interrupt entry and the switch.
 *
 * Every interrupt that calls the scheduler is level 1 and runs to its end with levels 1 to 3 masked; the switch is the
 * last thing it does. The interrupted window stays where it is and the handler gets the next one, so an interrupt that
 * switches nothing spills nothing: all windows go to the task's stack only when the task is switched out.
 *
 * MISC0 holds this core's dsched_xtensa_cpu_t; MISC1 to MISC3 belong to the fatal path.
 *
 * With DSCHED_XTENSA_CHAIN the image that hosts the port answers what the port does not: other exceptions, levels 2 and
 * up (rtos_trap_*). It is entered as the hardware would enter it, with a0 as it was.
 */
#include <xtensa/config/core-isa.h>

#include "dsched_xtensa.h"

#if XCHAL_NUM_AREGS != 64 || XCHAL_EXCM_LEVEL != 3 || XCHAL_DEBUGLEVEL != 6
#error "written for 64 address registers, EXCM level 3 and debug level 6"
#endif

/* The table. ESP-IDF's linker script has a place for each vector, at the start of the internal code RAM, and its first C
 * code points the processor there: an image it hosts fills those places. */
#ifdef DSCHED_XTENSA_CHAIN
    .macro  vector name, offset
    .section .\name\().text, "ax"
    .endm
    .section .WindowVectors.text, "ax"
#else
    .macro  vector name, offset
    .org    \offset
    .endm
    .section .iram1.dsched_vectors, "ax"
    .balign 1024
#endif
    .global dsched_xtensa_vectors
dsched_xtensa_vectors:

/* The six window vectors: the save areas are the windowed ABI's. */
    .org 0x000
of4:
    s32e    a0, a5, -16
    s32e    a1, a5, -12
    s32e    a2, a5, -8
    s32e    a3, a5, -4
    rfwo

    .org 0x040
uf4:
    l32e    a0, a5, -16
    l32e    a1, a5, -12
    l32e    a2, a5, -8
    l32e    a3, a5, -4
    rfwu

    .org 0x080
of8:
    s32e    a0, a9, -16
    l32e    a0, a1, -12
    s32e    a1, a9, -12
    s32e    a2, a9, -8
    s32e    a3, a9, -4
    s32e    a4, a0, -32
    s32e    a5, a0, -28
    s32e    a6, a0, -24
    s32e    a7, a0, -20
    rfwo

    .org 0x0C0
uf8:
    l32e    a0, a9, -16
    l32e    a1, a9, -12
    l32e    a2, a9, -8
    l32e    a7, a1, -12
    l32e    a3, a9, -4
    l32e    a4, a7, -32
    l32e    a5, a7, -28
    l32e    a6, a7, -24
    l32e    a7, a7, -20
    rfwu

    .org 0x100
of12:
    s32e    a0, a13, -16
    l32e    a0, a1, -12
    s32e    a1, a13, -12
    s32e    a2, a13, -8
    s32e    a3, a13, -4
    s32e    a4, a0, -48
    s32e    a5, a0, -44
    s32e    a6, a0, -40
    s32e    a7, a0, -36
    s32e    a8, a0, -32
    s32e    a9, a0, -28
    s32e    a10, a0, -24
    s32e    a11, a0, -20
    rfwo

    .org 0x140
uf12:
    l32e    a0, a13, -16
    l32e    a1, a13, -12
    l32e    a2, a13, -8
    l32e    a11, a1, -12
    l32e    a3, a13, -4
    l32e    a4, a11, -48
    l32e    a5, a11, -44
    l32e    a6, a11, -40
    l32e    a7, a11, -36
    l32e    a8, a11, -32
    l32e    a9, a11, -28
    l32e    a10, a11, -24
    l32e    a11, a11, -20
    rfwu

    vector  Level2InterruptVector, XCHAL_INTLEVEL2_VECOFS
    wsr.excsave2 a0
    j       level2
    vector  Level3InterruptVector, XCHAL_INTLEVEL3_VECOFS
    wsr.excsave3 a0
    j       level3
    vector  Level4InterruptVector, XCHAL_INTLEVEL4_VECOFS
    wsr.excsave4 a0
    j       level4
    vector  Level5InterruptVector, XCHAL_INTLEVEL5_VECOFS
    wsr.excsave5 a0
    j       level5
    vector  DebugExceptionVector, XCHAL_DEBUG_VECOFS
    wsr.excsave6 a0
    j       debug
    vector  NMIExceptionVector, XCHAL_NMI_VECOFS
    wsr.excsave7 a0
    j       level7
    vector  KernelExceptionVector, XCHAL_KERNEL_VECOFS
    wsr.excsave1 a0
    j       kernel
    vector  UserExceptionVector, XCHAL_USER_VECOFS
    wsr.excsave1 a0
    j       user
    vector  DoubleExceptionVector, XCHAL_DOUBLEEXC_VECOFS
    wsr.excsave1 a0
    j       double
#ifndef DSCHED_XTENSA_CHAIN
    .org 0x400
#endif

    .section .iram1.dsched_trap, "ax"
    .literal_position

/* PS of a handler: windows on, kernel vectors (UM = 0), levels 1 to 3 masked. */
    .macro  handler_ps at, level=3
    movi    \at, 1
    slli    \at, \at, 18
    addi    \at, \at, \level
    wsr.ps \at
    rsync
    .endm

/* Forgets every window but the current one. */
    .macro  drop_windows at
    rsr.windowbase \at
    ssl     \at
    movi    \at, 1
    sll     \at, \at
    wsr.windowstart \at
    rsync
    .endm

/* Touching a12 makes the overflow vectors save the three windows ahead; five steps go round the register file and
 * stop short of the current window. */
    .macro  spill_windows
    .rept   4
    and     a12, a12, a12
    rotw    3
    .endr
    and     a12, a12, a12
    rotw    4
    .endm

/* The vector unit's 18 words, at a6 (a2 = 0 for zero). */
    .macro  pie_words what
    .set    off, 0
    .irp    r, ACCX_0, ACCX_1, QACC_H_0, QACC_H_1, QACC_H_2, QACC_H_3, QACC_H_4, QACC_L_0, QACC_L_1, QACC_L_2, QACC_L_3, QACC_L_4, SAR_BYTE, FFT_BIT_WIDTH, UA_STATE_0, UA_STATE_1, UA_STATE_2, UA_STATE_3
    .ifc    \what, save
    rur.\r a7
    s32i    a7, a6, off
    .endif
    .ifc    \what, load
    l32i    a7, a6, off
    wur.\r a7
    .endif
    .ifc    \what, zero
    wur.\r a2
    .endif
    .set    off, off + 4
    .endr
    .endm

/* a6 = fn(a8), called on the stack a6. */
    .align  4
run_on:
    entry   a1, 32
    movsp   a1, a2
    mov     a6, a4
    callx4  a3
    mov     a2, a6
    retw

    .align  4
user:
    rsr.exccause a0
    beqi    a0, 1, windows
    beqi    a0, 4, interrupt
    beqi    a0, 5, alloca
    addi    a0, a0, -32
    beqz    a0, first_fpu
    addi    a0, a0, -3
    beqz    a0, first_pie
    j       fatal_user

/* A handler has no interrupt of level 1 and no coprocessor. */
kernel:
    rsr.exccause a0
    beqi    a0, 5, alloca
    j       fatal_kernel

/* SYSCALL 0 asks for every caller's registers in its stack: setjmp(), which is in the chip's ROM, starts so. Another
 * number gets -1. The words used here are under the 16 bytes where a caller's registers may land. */
windows:
    addi    a0, a1, -64
    s32i    a2, a0, 0
    s32i    a3, a0, 4
    rsr.epc1 a2
    addi    a2, a2, 3
    s32i    a2, a0, 8
    rsr.ps  a2
    s32i    a2, a0, 12
    extui   a2, a2, 0, 4
    movi    a3, 3
    maxu    a2, a2, a3
    movi    a3, 0x40020                 /* WOE and UM, with EXCM off for the overflow vectors */
    or      a2, a2, a3
    wsr.ps  a2
    rsync
    spill_windows
    l32i    a2, a0, 12
    wsr.ps  a2
    rsync
    l32i    a2, a0, 8
    wsr.epc1 a2
    l32i    a3, a0, 4
    l32i    a2, a0, 0
    movi    a0, -1
    movnez  a2, a0, a2
    rsr.excsave1 a0
    rfe

/* --- The interrupt ------------------------------------------------------------------------------------------ */

interrupt:
    rsr.misc0 a0
    s32i    a2, a0, DSCHED_XT_C_A2
    s32i    a3, a0, DSCHED_XT_C_A3
#ifdef DSCHED_XTENSA_STAMP
    rsr.ccount a2
    s32i    a2, a0, DSCHED_XT_C_STAMP
#endif
    l32i    a2, a0, DSCHED_XT_C_LIMIT
    addi    a3, a1, -80
    addi    a3, a3, -80
    bltu    a3, a2, overflow
    s32i    a1, a3, DSCHED_XT_F_A(1)
    s32i    a4, a3, DSCHED_XT_F_A(4)
    s32i    a5, a3, DSCHED_XT_F_A(5)
    s32i    a6, a3, DSCHED_XT_F_A(6)
    s32i    a7, a3, DSCHED_XT_F_A(7)
    s32i    a8, a3, DSCHED_XT_F_A(8)
    s32i    a9, a3, DSCHED_XT_F_A(9)
    s32i    a10, a3, DSCHED_XT_F_A(10)
    s32i    a11, a3, DSCHED_XT_F_A(11)
    s32i    a12, a3, DSCHED_XT_F_A(12)
    s32i    a13, a3, DSCHED_XT_F_A(13)
    s32i    a14, a3, DSCHED_XT_F_A(14)
    s32i    a15, a3, DSCHED_XT_F_A(15)
    l32i    a2, a0, DSCHED_XT_C_A2
    s32i    a2, a3, DSCHED_XT_F_A(2)
    l32i    a2, a0, DSCHED_XT_C_A3
    s32i    a2, a3, DSCHED_XT_F_A(3)
    rsr.excsave1 a2
    s32i    a2, a3, DSCHED_XT_F_A(0)
    rsr.epc1 a2
    s32i    a2, a3, DSCHED_XT_F_PC
    rsr.ps a2
    s32i    a2, a3, DSCHED_XT_F_PS
    rsr.sar a2
    s32i    a2, a3, DSCHED_XT_F_SAR
    rsr.lbeg a2
    s32i    a2, a3, DSCHED_XT_F_LBEG
    rsr.lend a2
    s32i    a2, a3, DSCHED_XT_F_LEND
    rsr.lcount a2
    s32i    a2, a3, DSCHED_XT_F_LCOUNT
    rsr.br a2
    s32i    a2, a3, DSCHED_XT_F_BR
    rsr.scompare1 a2
    s32i    a2, a3, DSCHED_XT_F_SCOMPARE1
    rsr.acclo a2
    s32i    a2, a3, DSCHED_XT_F_ACCLO
    rsr.acchi a2
    s32i    a2, a3, DSCHED_XT_F_ACCHI
    rsr.cpenable a2
    s32i    a2, a3, DSCHED_XT_F_CPENABLE
    movi    a2, 0
    wsr.lcount a2
    wsr.cpenable a2
    mov     a2, a0
    handler_ps a0
    /* From here on a2 is the core's record and a3 the frame. */
    l32i    a6, a2, DSCHED_XT_C_IRQ_SP
    moveqz  a6, a3, a6
    movi    a7, dsched_xtensa_dispatch
    call4   run_on
    beqz    a6, restore

/* --- The switch ----------------------------------------------------------------------------------------------- */

    spill_windows
    rsr.m0 a4
    s32i    a4, a3, DSCHED_XT_F_M(0)
    rsr.m1 a4
    s32i    a4, a3, DSCHED_XT_F_M(1)
    rsr.m2 a4
    s32i    a4, a3, DSCHED_XT_F_M(2)
    rsr.m3 a4
    s32i    a4, a3, DSCHED_XT_F_M(3)
    rur.threadptr a4
    s32i    a4, a3, DSCHED_XT_F_THREADPTR
    l32i    a5, a2, DSCHED_XT_C_LIMIT
    s32i    a5, a3, DSCHED_XT_F_LIMIT
    l32i    a4, a3, DSCHED_XT_F_CPENABLE
    beqz    a4, choose
    addmi   a6, a3, -256
    addi    a6, a6, 256 - DSCHED_XT_FPU_BYTES - DSCHED_XT_PIE_BYTES
    bltu    a6, a5, overflow
    wsr.cpenable a4
    rsync
    bbci    a4, DSCHED_XT_CP_FPU, 1f
    addi    a5, a3, -DSCHED_XT_FPU_BYTES
    .irp    n, 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15
    ssi     f\n, a5, 4 * \n
    .endr
    rur.fcr a7
    s32i    a7, a5, 64
    rur.fsr a7
    s32i    a7, a5, 68
1:  bbci    a4, DSCHED_XT_CP_PIE, choose
    .irp    n, 0, 1, 2, 3, 4, 5, 6, 7
    ee.vst.128.ip q\n, a6, 16
    .endr
    pie_words save
choose:
    l32i    a6, a2, DSCHED_XT_C_IRQ_SP
    movi    a7, dsched_switch
    mov     a8, a3
    call4   run_on
    mov     a3, a6
load:
    l32i    a4, a3, DSCHED_XT_F_LIMIT
    s32i    a4, a2, DSCHED_XT_C_LIMIT
    addi    a4, a4, -DSCHED_XT_GUARD
    wsr.dbreaka0 a4
    l32i    a4, a3, DSCHED_XT_F_M(0)
    wsr.m0 a4
    l32i    a4, a3, DSCHED_XT_F_M(1)
    wsr.m1 a4
    l32i    a4, a3, DSCHED_XT_F_M(2)
    wsr.m2 a4
    l32i    a4, a3, DSCHED_XT_F_M(3)
    wsr.m3 a4
    l32i    a4, a3, DSCHED_XT_F_THREADPTR
    wur.threadptr a4
    l32i    a4, a3, DSCHED_XT_F_CPENABLE
    beqz    a4, restore
    wsr.cpenable a4
    rsync
    bbci    a4, DSCHED_XT_CP_FPU, 1f
    addi    a5, a3, -DSCHED_XT_FPU_BYTES
    .irp    n, 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15
    lsi     f\n, a5, 4 * \n
    .endr
    l32i    a7, a5, 64
    wur.fcr a7
    l32i    a7, a5, 68
    wur.fsr a7
1:  bbci    a4, DSCHED_XT_CP_PIE, restore
    addmi   a6, a3, -256
    addi    a6, a6, 256 - DSCHED_XT_FPU_BYTES - DSCHED_XT_PIE_BYTES
    .irp    n, 0, 1, 2, 3, 4, 5, 6, 7
    ee.vld.128.ip q\n, a6, 16
    .endr
    pie_words load

/* The saved PS has EXCM set: windows are not checked from the write on, and rfe clears it. */
restore:
    l32i    a0, a3, DSCHED_XT_F_PS
    wsr.ps a0
    rsync
    l32i    a0, a3, DSCHED_XT_F_PC
    wsr.epc1 a0
    l32i    a0, a3, DSCHED_XT_F_SAR
    wsr.sar a0
    l32i    a0, a3, DSCHED_XT_F_LBEG
    wsr.lbeg a0
    l32i    a0, a3, DSCHED_XT_F_LEND
    wsr.lend a0
    l32i    a0, a3, DSCHED_XT_F_LCOUNT
    wsr.lcount a0
    l32i    a0, a3, DSCHED_XT_F_BR
    wsr.br a0
    l32i    a0, a3, DSCHED_XT_F_SCOMPARE1
    wsr.scompare1 a0
    l32i    a0, a3, DSCHED_XT_F_ACCLO
    wsr.acclo a0
    l32i    a0, a3, DSCHED_XT_F_ACCHI
    wsr.acchi a0
    l32i    a0, a3, DSCHED_XT_F_CPENABLE
    wsr.cpenable a0
    isync
    l32i    a0, a3, DSCHED_XT_F_A(0)
    l32i    a1, a3, DSCHED_XT_F_A(1)
    l32i    a2, a3, DSCHED_XT_F_A(2)
    l32i    a4, a3, DSCHED_XT_F_A(4)
    l32i    a5, a3, DSCHED_XT_F_A(5)
    l32i    a6, a3, DSCHED_XT_F_A(6)
    l32i    a7, a3, DSCHED_XT_F_A(7)
    l32i    a8, a3, DSCHED_XT_F_A(8)
    l32i    a9, a3, DSCHED_XT_F_A(9)
    l32i    a10, a3, DSCHED_XT_F_A(10)
    l32i    a11, a3, DSCHED_XT_F_A(11)
    l32i    a12, a3, DSCHED_XT_F_A(12)
    l32i    a13, a3, DSCHED_XT_F_A(13)
    l32i    a14, a3, DSCHED_XT_F_A(14)
    l32i    a15, a3, DSCHED_XT_F_A(15)
    l32i    a3, a3, DSCHED_XT_F_A(3)
    rfe

/* The task has no room for its frame, or wrote into its guard: it is not saved and never runs again. What interrupted
 * it is still pending and is taken after the switch. */
overflow:
    drop_windows a2
    rsr.misc0 a2
    l32i    a1, a2, DSCHED_XT_C_IRQ_SP
    movi    a0, 0
    wsr.lcount a0
    wsr.cpenable a0
    handler_ps a0
    movi    a4, dsched_stack_fault
    callx4  a4
    movi    a6, 0
    movi    a4, dsched_switch
    callx4  a4
    mov     a3, a6
    j       load

/* void dsched_xtensa_enter(dsched_xtensa_cpu_t *cpu, void *frame, volatile unsigned *left): the first task of a core.
 * `left`, if any, becomes 1 once nothing reads the stack of the caller any more. */
    .global dsched_xtensa_enter
    .type   dsched_xtensa_enter, @function
    .align  4
dsched_xtensa_enter:
    entry   a1, 32
    drop_windows a5
    handler_ps a5
    movi    a5, 1
    beqz    a4, 1f
    memw
    s32i    a5, a4, 0
1:  slli    a4, a5, 31
    wsr.dbreakc0 a4
    j       load

/* Where a new task starts, with its entry in a2 and the argument in a3. */
    .global dsched_xtensa_task_start
    .align  4
dsched_xtensa_task_start:
    movi    a0, 0
    mov     a6, a3
    callx4  a2
    movi    a4, dsched_task_exit
    callx4  a4

/* --- Other exceptions ------------------------------------------------------------------------------------------- */

/* A coprocessor is off until the task's first instruction for it, which starts from zeroed registers. */
first_fpu:
    rsr.misc0 a0
    s32i    a2, a0, DSCHED_XT_C_A2
    rsr.cpenable a2
    addi    a2, a2, 1 << DSCHED_XT_CP_FPU
    wsr.cpenable a2
    rsync
    movi    a2, 0
    .irp    n, 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15
    wfr     f\n, a2
    .endr
    wur.fcr a2
    wur.fsr a2
    l32i    a2, a0, DSCHED_XT_C_A2
    rsr.excsave1 a0
    rfe

first_pie:
    rsr.misc0 a0
    s32i    a2, a0, DSCHED_XT_C_A2
    rsr.cpenable a2
    addi    a2, a2, 1 << DSCHED_XT_CP_PIE
    wsr.cpenable a2
    rsync
    movi    a2, 0
    .irp    n, 0, 1, 2, 3, 4, 5, 6, 7
    ee.zero.q q\n
    .endr
    pie_words zero
    l32i    a2, a0, DSCHED_XT_C_A2
    rsr.excsave1 a0
    rfe

/* MOVSP while the caller's window is in memory. The caller is brought back as if this window had returned to it: OWB is
 * this window, WINDOWBASE the caller's, and the underflow vector ends with a return to the MOVSP, which then moves.
 * The registers under this window are free: their owner is the one in memory. */
alloca:
    rsr.excsave1 a0
    rotw    -1
    rsr.windowbase a1
    addi    a1, a1, 1
    rsr.ps a0
    extui   a2, a0, 8, 4
    xor     a1, a1, a2
    extui   a1, a1, 0, 4
    slli    a1, a1, 8
    xor     a0, a0, a1
    wsr.ps a0
    rsync
    bbsi    a4, 31, 1f
    j       uf4
1:  rotw    -1
    bbsi    a8, 30, 2f
    j       uf8
2:  rotw    -1
    j       uf12

/* A store into the guard of a task that masks nothing loses the task. With interrupts masked it may hold the
 * scheduler's lock: that is fatal, like a store into the guard of the interrupt stack (watchpoint 1). */
debug:
    rsr.debugcause a0
    bbci    a0, 2, level6
    extui   a0, a0, 8, 4
    bnez    a0, level6
    rsr.eps6 a0
    bbci    a0, 5, level6
    extui   a0, a0, 0, 4
    bnez    a0, level6
    j       overflow

/* --- The end ---------------------------------------------------------------------------------------------------- */

#ifdef DSCHED_XTENSA_CHAIN
    .macro  chain name, vector, save
\name:
    rsr.\save a0
    j       \vector
    .endm

    chain   fatal_user, rtos_trap_fault, excsave1
    /* A fault in a handler goes the same way, so that its cause is reported. */
    chain   fatal_kernel, rtos_trap_fault, excsave1
    chain   double, rtos_trap_double, excsave1
    chain   level2, rtos_trap_level2, excsave2
    chain   level3, rtos_trap_level3, excsave3
    chain   level4, rtos_trap_level4, excsave4
    chain   level5, rtos_trap_level5, excsave5
    chain   level6, rtos_trap_debug, excsave6
    chain   level7, rtos_trap_level7, excsave7
#else
    .macro  fatal_entry name, kind, epc, eps, save
\name:
    wsr.misc1 a1
    rsr.misc0 a1
    addi    a1, a1, DSCHED_XT_C_FAULT
    movi    a0, \kind
    s32i    a0, a1, DSCHED_XT_X_KIND
    rsr.\epc a0
    s32i    a0, a1, DSCHED_XT_X_PC
    rsr.\eps a0
    s32i    a0, a1, DSCHED_XT_X_PS
    rsr.\save a0
    s32i    a0, a1, DSCHED_XT_X_A0
    j       fatal
    .endm

    fatal_entry fatal_user, DSCHED_XT_KIND_USER, epc1, ps, excsave1
    fatal_entry fatal_kernel, DSCHED_XT_KIND_KERNEL, epc1, ps, excsave1
    fatal_entry double, DSCHED_XT_KIND_DOUBLE, depc, ps, excsave1
    fatal_entry level2, 2, epc2, eps2, excsave2
    fatal_entry level3, 3, epc3, eps3, excsave3
    fatal_entry level4, 4, epc4, eps4, excsave4
    fatal_entry level5, 5, epc5, eps5, excsave5
    fatal_entry level6, 6, epc6, eps6, excsave6
    fatal_entry level7, 7, epc7, eps7, excsave7

/* Copies the whole register file: the callers of the faulting function may exist nowhere else. */
fatal:
    rsr.exccause a0
    s32i    a0, a1, DSCHED_XT_X_CAUSE
    rsr.excvaddr a0
    s32i    a0, a1, DSCHED_XT_X_VADDR
    rsr.windowbase a0
    s32i    a0, a1, DSCHED_XT_X_WINDOWBASE
    rsr.windowstart a0
    s32i    a0, a1, DSCHED_XT_X_WINDOWSTART
    addi    a0, a1, DSCHED_XT_X_AR
    wsr.misc2 a0
    l32i    a0, a1, DSCHED_XT_X_A0
    rsr.misc1 a1
    .rept   16
    wsr.misc3 a0
    rsr.misc2 a0
    s32i    a1, a0, 4
    s32i    a2, a0, 8
    s32i    a3, a0, 12
    rsr.misc3 a1
    s32i    a1, a0, 0
    addi    a0, a0, 16
    wsr.misc2 a0
    rotw    1
    .endr
    drop_windows a2
    rsr.misc0 a2
    l32i    a1, a2, DSCHED_XT_C_FATAL_SP
    movi    a0, 0
    wsr.lcount a0
    wsr.cpenable a0
    handler_ps a0, 5
    addi    a6, a2, DSCHED_XT_C_FAULT
    movi    a4, dsched_xtensa_fatal
    callx4  a4
#endif
