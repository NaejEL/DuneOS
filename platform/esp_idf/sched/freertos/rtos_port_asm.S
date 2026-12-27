/*
 * rtos_port_asm.S — what the vectors of arch/xtensa_lx7/sched leave to ESP-IDF's side: a fault of a task or of a
 * handler, which the kernel may outlive (supervisor.c), and the ends without return: the two watchdogs, an access with
 * the cache off, a debug exception, a fault inside a fault.
 *
 * All of them write ESP-IDF's frame (XtExcFrame) under the interrupted code's stack pointer and call C with it, so the
 * panic code, the kernel's handler and the fault record read the same thing. They are entered as the hardware would
 * enter them, with a0 as it was.
 */
#include <xtensa/config/core-isa.h>

#include "sdkconfig.h"

#include "esp_private/panic_reason.h"
#include "soc/soc.h"
#include "xtensa_context.h"

#define PS_OF_C(level) (PS_INTLEVEL(level) | PS_UM | PS_WOE)

    .section .iram1.rtos_traps, "ax"
    .literal_position

/* The frame, from the registers this kind of entry left its state in. */
    .macro  frame epc, eps, save
    mov     a0, a1
    addi    a1, a1, -XT_STK_FRMSZ
    s32i    a0, a1, XT_STK_A1
    s32e    a0, a1, -12                 /* these two for a backtrace that starts in the C code */
    rsr.\eps a0
    s32i    a0, a1, XT_STK_PS
    rsr.\epc a0
    s32i    a0, a1, XT_STK_PC
    rsr.\save a0
    s32i    a0, a1, XT_STK_A0
    s32e    a0, a1, -16
    rsr.exccause a0
    s32i    a0, a1, XT_STK_EXCCAUSE
    rsr.excvaddr a0
    s32i    a0, a1, XT_STK_EXCVADDR
    call0   save
    .endm

/* The other registers, then every window to the stacks of the callers: the frame alone does not name them. */
    .align  4
save:
    .irp    n, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15
    s32i    a\n, a1, XT_STK_A\n
    .endr
    s32i    a0, a1, XT_STK_TMP0
    rsr.sar a2
    s32i    a2, a1, XT_STK_SAR
    rsr.lbeg a2
    s32i    a2, a1, XT_STK_LBEG
    rsr.lend a2
    s32i    a2, a1, XT_STK_LEND
    movi    a2, 0
    xsr.lcount a2
    s32i    a2, a1, XT_STK_LCOUNT
    rsr.epc1 a2
    s32i    a2, a1, XT_STK_TMP1
    rsr.ps  a2
    s32i    a2, a1, XT_STK_TMP2
    /* The overflow vectors need PS.EXCM off, hence the interrupts masked to at least where they were. */
    extui   a2, a2, 0, 4
    movi    a3, XCHAL_EXCM_LEVEL
    maxu    a2, a2, a3
    movi    a3, PS_UM | PS_WOE
    or      a2, a2, a3
    l32i    a3, a1, XT_STK_A3
    wsr.ps  a2
    l32i    a2, a1, XT_STK_A2
    addi    a1, a1, XT_STK_FRMSZ
    rsync
    .rept   4
    and     a12, a12, a12
    rotw    3
    .endr
    and     a12, a12, a12
    rotw    4
    addi    a1, a1, -XT_STK_FRMSZ
    l32i    a2, a1, XT_STK_TMP2
    wsr.ps  a2
    rsync
    l32i    a2, a1, XT_STK_TMP1
    wsr.epc1 a2
    l32i    a0, a1, XT_STK_TMP0
    ret

/* a0 of the C code: the place of the fault, dressed as the return address of a call4. */
    .macro  called_from_the_fault
    l32i    a0, a1, XT_STK_PC
    movi    a5, 0xC0000000
    or      a0, a0, a5
    addx2   a0, a5, a0
    .endm

/* What ESP-IDF's panic code writes in the place of an address that holds no code, to end a backtrace. */
    .align  4
    .global __wrap__invalid_pc_placeholder
__wrap__invalid_pc_placeholder:
    entry   a1, 16

/* Never returns: panicHandler() restarts the chip. */
    .align  4
panic:
    s32i    a2, a1, XT_STK_EXCCAUSE
    movi    a3, PS_OF_C(5)
    wsr.ps  a3
    rsync
    called_from_the_fault
    mov     a6, a1
    movi    a4, panicHandler
    callx4  a4
1:  j       1b

    .global rtos_trap_fault
    .type   rtos_trap_fault, @function
    .align  4
rtos_trap_fault:
    frame   epc1, ps, excsave1
    movi    a3, PS_OF_C(4)
    wsr.ps  a3
    rsync
    called_from_the_fault
    /* xt_set_exception_handler()'s table: one entry for each core, cause after cause. */
    l32i    a2, a1, XT_STK_EXCCAUSE
    rsr.prid a3
    extui   a3, a3, 13, 1
    addx2   a2, a2, a3
    movi    a3, _xt_exception_table
    addx4   a3, a2, a3
    l32i    a4, a3, 0
    mov     a6, a1
    callx4  a4
    /* The handler may have written another place to go on from. */
    l32i    a2, a1, XT_STK_LBEG
    wsr.lbeg a2
    l32i    a2, a1, XT_STK_LEND
    wsr.lend a2
    l32i    a2, a1, XT_STK_LCOUNT
    wsr.lcount a2
    l32i    a2, a1, XT_STK_SAR
    wsr.sar a2
    .irp    n, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15
    l32i    a\n, a1, XT_STK_A\n
    .endr
    l32i    a0, a1, XT_STK_PS
    wsr.ps  a0
    rsync
    l32i    a0, a1, XT_STK_PC
    wsr.epc1 a0
    l32i    a0, a1, XT_STK_A0
    l32i    a1, a1, XT_STK_A1
    rfe

/* The interrupt watchdog and the cache's error, the only two sources ESP-IDF gives this level. */
    .global rtos_trap_level4
    .type   rtos_trap_level4, @function
    .align  4
rtos_trap_level4:
    frame   epc4, eps4, excsave4
    movi    a2, PANIC_RSN_CACHEERR
    rsr.interrupt a3
    bbci    a3, ETS_CACHEERR_INUM, 1f
    /* It cannot be cleared, only silenced. */
    rsr.intenable a3
    movi    a4, ~(1 << ETS_CACHEERR_INUM)
    and     a3, a3, a4
    wsr.intenable a3
    j       panic
1:  movi    a2, PANIC_RSN_INTWDT_CPU0
    movi    a3, int_wdt_cpu1_ticked
    l8ui    a3, a3, 0
    bnez    a3, 2f
    movi    a2, PANIC_RSN_INTWDT_CPU1
2:  j       panic

    .macro  last name, epc, eps, save, reason
    .global \name
    .type   \name, @function
    .align  4
\name:
    frame   \epc, \eps, \save
    movi    a2, \reason
    j       panic
    .endm

    last    rtos_trap_debug, epc6, eps6, excsave6, PANIC_RSN_DEBUGEXCEPTION
    last    rtos_trap_double, depc, ps, excsave1, PANIC_RSN_DOUBLEEXCEPTION
    /* Nothing is given these levels. */
    last    rtos_trap_level2, epc2, eps2, excsave2, PANIC_RSN_NONE
    last    rtos_trap_level3, epc3, eps3, excsave3, PANIC_RSN_NONE
    last    rtos_trap_level5, epc5, eps5, excsave5, PANIC_RSN_NONE
    last    rtos_trap_level7, epc7, eps7, excsave7, PANIC_RSN_NONE
