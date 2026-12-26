/* Every hart starts here with its number in a0. */
    .section .entry, "ax"
    .global _start
_start:
    csrci   mstatus, 8
    la      t0, rv_vectors
    csrw    mtvec, t0
    la      sp, __stack_top_core0
    beqz    a0, 1f
    la      sp, __stack_top_core1
1:  j       qemu_start

/* uint32_t sh_call(uint32_t op, const void *arg): the three instructions QEMU takes for a semihosting call. */
    .section .text.sh_call, "ax"
    .balign 16
    .option push
    .option norvc
    .global sh_call
sh_call:
    slli    x0, x0, 0x1f
    ebreak
    srai    x0, x0, 7
    ret
    .option pop
