/* The flash image: a few words in flash that copy the SRAM image out of flash into SRAM and
 * enter it. The boot ROM finds the IMAGE_DEF below in the first 4 kB (§5.9.5.1) and enters the
 * flash vector table's reset handler (§5.9.5: no boot stage 2 is needed on the RP2350).
 * The payload starts at a 4 kB boundary so the stage itself never grows into it. */
    .syntax unified
    .cpu cortex-m33
    .thumb

    .section .stage1_vectors, "a"
    .word   0x20082000                  /* initial stack pointer: the top of SRAM */
    .word   stage1_reset + 1
    .word   stage1_hang + 1             /* NMI */
    .word   stage1_hang + 1             /* HardFault */

    .section .stage1_imagedef, "a"
    .word   0xffffded3
    .word   0x10210142
    .word   0x000001ff
    .word   0x00000000
    .word   0xab123579

    .section .stage1_text, "ax"
    .thumb_func
stage1_hang:
    b       stage1_hang

    .thumb_func
    .global stage1_reset
stage1_reset:
    ldr     r0, =__payload_start
    ldr     r1, =0x20000000
    ldr     r2, =__payload_end
1:  cmp     r0, r2
    bhs     2f
    ldmia   r0!, {r3}
    stmia   r1!, {r3}
    b       1b
2:  dsb
    isb
    ldr     r0, =0x20000000
    ldr     r1, [r0]
    msr     msp, r1
    ldr     r1, [r0, #4]
    bx      r1
    .ltorg

    .section .payload, "a"
    .incbin PAYLOAD_BIN
