/* The first word of the image: the boot ROM enters a RISC-V RAM image at its lowest address (datasheet 5.9.5.2), and the
 * watchdog reboot comes back here. */
    .section .vectors, "ax"
    .global Reset_Handler
Reset_Handler:
    csrci   mstatus, 8
    csrw    mie, zero
    la      sp, __stack_top_core0
    la      t0, rv_vectors
    csrw    mtvec, t0
    j       rv_start
