/* Traps go through one address (mtvec, direct). The scheduler port has its own vectors and ends here for what it cannot
 * answer. The registers go to a static record: the faulting stack may be the reason for the fault. */
    .section .text.rv_vectors, "ax"
    .balign 4
    .global rv_vectors
    .global dsched_riscv_fatal
rv_vectors:
dsched_riscv_fatal:
    csrw    mscratch, sp
    csrr    sp, mhartid
    bnez    sp, 1f
    la      sp, rv_fault_record
    j       2f
1:  la      sp, rv_fault_record + 144
2:  sw      x1, 4(sp)
    .irp n, 3,4,5,6,7,8,9,10,11,12,13,14,15,16,17,18,19,20,21,22,23,24,25,26,27,28,29,30,31
    sw      x\n, 4*\n(sp)
    .endr
    csrr    t0, mscratch
    csrr    t1, mcause
    csrr    t2, mepc
    csrr    t3, mstatus
    csrr    t4, mhartid
    sw      zero, 0(sp)
    sw      t0, 8(sp)
    sw      t1, 128(sp)
    sw      t2, 132(sp)
    sw      t3, 136(sp)
    sw      t4, 140(sp)
    mv      a0, sp
    la      sp, __stack_top_core0
    beqz    t4, 3f
    la      sp, __stack_top_core1
3:  j       rv_on_fault

    .section .bss.rv_fault_record, "aw", @nobits
    .balign 16
rv_fault_record:
    .space 2 * 144
