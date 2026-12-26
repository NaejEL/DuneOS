/*
 * contract_regs_xtensa.S — contract_regs_round(seed) for the LX7 cores (contract.h): fills every register a switch must
 * keep with values made from `seed`, goes through contract_switch_point() at the bottom of a chain of windows, and
 * returns how many checks failed. The second half holds what a call may change while the timer switches tasks between
 * two instructions.
 */
    .set    BUF, 32             /* 32 words for the vector registers, and 32 to read them back */
    .set    BACK, 160
    .set    FRAME, 304

    .macro  check at, want      /* a2 counts */
    beq     \at, \want, 1f
    addi    a2, a2, 1
1:
    .endm

    .section .text.contract_regs, "ax"
    .literal_position

/* unsigned chain(unsigned n, unsigned seed): n calls deep, by CALL4, CALL8 and CALL12 in turn. Each level keeps the
 * registers its kind of call promises to keep. */
    .align  4
chain:
    entry   a1, 48
    beqz    a2, bottom
    extui   a4, a2, 0, 2
    beqi    a4, 1, by8
    beqi    a4, 2, by12
    s32i    a3, a1, 0
    addi    a6, a2, -1
    mov     a7, a3
    call4   chain
    l32i    a4, a1, 0
    mov     a5, a6
    beq     a4, a3, 1f
    addi    a5, a5, 1
1:  mov     a2, a5
    retw
by8:
    add     a4, a3, a2
    addi    a5, a4, 5
    addi    a6, a4, 6
    addi    a7, a4, 7
    addi    a10, a2, -1
    mov     a11, a3
    call8   chain
    mov     a2, a10
    addi    a8, a4, 5
    check   a5, a8
    addi    a8, a4, 6
    check   a6, a8
    addi    a8, a4, 7
    check   a7, a8
    retw
by12:
    add     a4, a3, a2
    addi    a5, a4, 5
    addi    a6, a4, 6
    addi    a7, a4, 7
    addi    a8, a4, 8
    addi    a9, a4, 9
    addi    a10, a4, 10
    addi    a11, a4, 11
    addi    a14, a2, -1
    mov     a15, a3
    call12  chain
    mov     a2, a14
    addi    a12, a4, 5
    check   a5, a12
    addi    a12, a4, 7
    check   a7, a12
    addi    a12, a4, 8
    check   a8, a12
    addi    a12, a4, 11
    check   a11, a12
    retw
bottom:
    call8   contract_switch_point
    movi    a2, 0
    retw

    .global contract_regs_round
    .type   contract_regs_round, @function
    .align  4
contract_regs_round:
    entry   a1, FRAME
    mov     a3, a2
#ifdef IMAGE_ON_QEMU
    /* The emulator runs vector instructions whatever CPENABLE says: the first one never traps. */
    rsr.cpenable a4
    movi    a5, 8
    or      a4, a4, a5
    wsr.cpenable a4
    rsync
#endif
    rsr.dbreaka0 a4
    s32i    a4, a1, 0
    rur.threadptr a5
    s32i    a5, a1, 4
    wur.threadptr a3
    .irp    n, 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15
    addi    a4, a3, \n
    wfr     f\n, a4
    .endr
    extui   a4, a3, 0, 2
    wur.fcr a4
    addi    a6, a1, BUF
    movi    a7, 32
    mov     a4, a3
1:  s32i    a4, a6, 0
    addi    a4, a4, 0x55
    addi    a6, a6, 4
    addi    a7, a7, -1
    bnez    a7, 1b
    addi    a6, a1, BUF
    .irp    n, 0, 1, 2, 3, 4, 5, 6, 7
    ee.vld.128.ip q\n, a6, 16
    .endr
    wur.accx_0 a3
    wur.ua_state_2 a3
    wur.qacc_h_1 a3
    wsr.m0  a3
    addi    a4, a3, 3
    wsr.m3  a4
    extui   a4, a3, 0, 8
    wsr.br  a4

    extui   a10, a3, 0, 4
    mov     a11, a3
    call8   chain
    mov     a2, a10

    rur.threadptr a4
    check   a4, a3
    .irp    n, 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15
    addi    a4, a3, \n
    rfr     a5, f\n
    check   a5, a4
    .endr
    rur.fcr a4
    extui   a5, a3, 0, 2
    check   a4, a5
    movi    a6, BACK
    add     a6, a1, a6
    .irp    n, 0, 1, 2, 3, 4, 5, 6, 7
    ee.vst.128.ip q\n, a6, 16
    .endr
    addi    a6, a1, BUF
    movi    a7, 32
2:  l32i    a4, a6, 0
    l32i    a5, a6, BACK - BUF
    check   a5, a4
    addi    a6, a6, 4
    addi    a7, a7, -1
    bnez    a7, 2b
    rur.accx_0 a4
    check   a4, a3
    rur.ua_state_2 a4
    check   a4, a3
    rur.qacc_h_1 a4
    check   a4, a3
    rsr.m0  a4
    check   a4, a3
    rsr.m3  a4
    addi    a5, a3, 3
    check   a4, a5
    rsr.br  a4
    extui   a5, a3, 0, 8
    check   a4, a5

    /* The watched zone is the task's own: unchanged, and under this stack pointer by less than its 8 KB. */
    rsr.dbreaka0 a4
    l32i    a5, a1, 0
    check   a4, a5
    sub     a5, a1, a4
    movi    a4, 0x2000
    bltu    a5, a4, 3f
    addi    a2, a2, 1
3:

    /* A zero-overhead loop, the shift amount, the accumulator and S32C1I's comparand, all in use between two switches. */
    extui   a4, a3, 0, 5
    ssr     a4
    wsr.scompare1 a3
    wsr.acclo a3
    extui   a5, a3, 0, 7
    wsr.acchi a5
    addi    a8, a3, 8
    addi    a9, a3, 9
    addi    a10, a3, 10
    addi    a11, a3, 11
    addi    a12, a3, 12
    addi    a13, a3, 13
    addi    a14, a3, 14
    addi    a15, a3, 15
    movi    a6, 0
    movi    a7, 60
    loop    a7, 4f
    addi    a6, a6, 1
    nop
4:  check   a6, a7
    rsr.sar a6
    check   a6, a4
    rsr.scompare1 a6
    check   a6, a3
    rsr.acclo a6
    check   a6, a3
    rsr.acchi a6
    check   a6, a5
    .irp    n, 8, 9, 10, 11, 12, 13, 14, 15
    addi    a6, a3, \n
    check   a\n, a6
    .endr
    l32i    a5, a1, 4
    wur.threadptr a5
    retw
