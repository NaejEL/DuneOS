/* start.S — where the ROM's loader enters the image, and where the ROM sends core 1. */
#include "dsched_xtensa.h"

    .section .iram1.start, "ax"
    .literal_position

    .macro  begin stack, main
    movi    a0, 0
    wsr.intenable a0
    movi    a0, 0x1F            /* EXCM: no window is checked while the window registers change */
    wsr.ps  a0
    rsync
    movi    a0, 0
    movi    a1, 1
    wsr.windowbase a0
    wsr.windowstart a1
    rsync
    movi    a0, 0
    movi    a1, \stack
    movi    a2, 0x40023         /* windows on, UM, levels 1 to 3 masked */
    wsr.ps  a2
    rsync
    movi    a4, \main
    callx4  a4
    .endm

    .global image_entry
    .align  4
image_entry:
#ifdef IMAGE_ON_QEMU
    /* The emulator has no ROM here: both cores come out of reset at the entry point. */
    rsr.prid a2
    bbsi    a2, 13, image_entry1
#endif
    begin   image_stack0_top, image_start0

    .global image_entry1
    .align  4
image_entry1:
    begin   image_stack1_top, image_start1
