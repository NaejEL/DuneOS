/* A program on the emulated core with nothing under it: a stack, the register window handlers of the Xtensa ISA manual
 * (4.7.1.3), and QEMU's semihosting for its output. */
#define SYS_EXIT 1

    .section .start, "ax"
    .global bare_entry
    .align 4
bare_entry:
    movi    a1, bare_stack - 64
    addi    a2, a1, -16
    s32i    a1, a2, 4           /* the caller's stack pointer a window handler looks up */
    movi    a0, 0
    movi    a2, 0x40020         /* PS: windows on, user mode, no interrupt masked */
    wsr.ps  a2
    rsync
    movi    a2, 0
    wsr.windowbase a2
    rsync
    movi    a2, 1
    wsr.windowstart a2
    rsync
    movi    a2, bare_vectors
    wsr.vecbase a2
    call8   main
    mov     a3, a10
1:  movi    a2, SYS_EXIT
    simcall
    j       1b

    .section .vectors, "ax"
    .align 1024
bare_vectors:
    .org 0x00
    s32e a0, a5, -16
    s32e a1, a5, -12
    s32e a2, a5, -8
    s32e a3, a5, -4
    rfwo
    .org 0x40
    l32e a0, a5, -16
    l32e a1, a5, -12
    l32e a2, a5, -8
    l32e a3, a5, -4
    rfwu
    .org 0x80
    s32e a0, a9, -16
    l32e a0, a1, -12
    s32e a1, a9, -12
    s32e a2, a9, -8
    s32e a3, a9, -4
    s32e a4, a0, -32
    s32e a5, a0, -28
    s32e a6, a0, -24
    s32e a7, a0, -20
    rfwo
    .org 0xC0
    l32e a0, a9, -16
    l32e a1, a9, -12
    l32e a2, a9, -8
    l32e a7, a1, -12
    l32e a3, a9, -4
    l32e a4, a7, -32
    l32e a5, a7, -28
    l32e a6, a7, -24
    l32e a7, a7, -20
    rfwu
    .org 0x100
    s32e a0, a13, -16
    l32e a0, a1, -12
    s32e a1, a13, -12
    s32e a2, a13, -8
    s32e a3, a13, -4
    s32e a4, a0, -48
    s32e a5, a0, -44
    s32e a6, a0, -40
    s32e a7, a0, -36
    s32e a8, a0, -32
    s32e a9, a0, -28
    s32e a10, a0, -24
    s32e a11, a0, -20
    rfwo
    .org 0x140
    l32e a0, a13, -16
    l32e a1, a13, -12
    l32e a2, a13, -8
    l32e a11, a1, -12
    l32e a3, a13, -4
    l32e a4, a11, -48
    l32e a5, a11, -44
    l32e a6, a11, -40
    l32e a7, a11, -36
    l32e a8, a11, -32
    l32e a9, a11, -28
    l32e a10, a11, -24
    l32e a11, a11, -20
    rfwu
    .org 0x300                  /* any exception ends the program with an error */
    movi a3, 77
    movi a2, SYS_EXIT
    simcall
    .org 0x340
    movi a3, 78
    movi a2, SYS_EXIT
    simcall
