/* The bare image of the RP2350, run entirely from SRAM (datasheet §4.2: 520 kB, the top two
 * 4 kB banks at 0x20080000 and 0x20081000 map to their own banks, one per core).
 *
 *   IMAGE  0x20000000  256 kB  vector table of core 0, IMAGE_DEF, code, read-only data and the
 *                              pristine copy of .data: this is what a UF2 file carries
 *   RWDATA 0x20040000  252 kB  .data, .bss, the vector table of core 1
 *   KEPT   0x2007F000    4 kB  survives a watchdog reboot: the fault record, never cleared
 *   STACK0 0x20080000    4 kB  interrupt stack of core 0 (SRAM8)
 *   STACK1 0x20081000    4 kB  interrupt stack of core 1 (SRAM9)
 */
MEMORY
{
    IMAGE  (rwx) : ORIGIN = 0x20000000, LENGTH = 0x40000
    RWDATA (rw)  : ORIGIN = 0x20040000, LENGTH = 0x3f000
    KEPT   (rw)  : ORIGIN = 0x2007f000, LENGTH = 0x1000
    STACK0 (rw)  : ORIGIN = 0x20080000, LENGTH = 0x1000
    STACK1 (rw)  : ORIGIN = 0x20081000, LENGTH = 0x1000
}

ENTRY(Reset_Handler)

SECTIONS
{
    .vectors : {
        __vectors_core0_start = .;
        KEEP(*(.vectors))
    } > IMAGE

    .imagedef : {
        . = ALIGN(4);
        KEEP(*(.imagedef))
    } > IMAGE

    .text : {
        . = ALIGN(4);
        *(.text .text.*)
        *(.rodata .rodata.*)
        . = ALIGN(4);
    } > IMAGE

    .init_array : {
        . = ALIGN(4);
        __init_array_start = .;
        KEEP(*(SORT(.init_array.*)))
        KEEP(*(.init_array))
        __init_array_end = .;
    } > IMAGE

    .data : ALIGN(4) {
        __data_start = .;
        *(.data .data.*)
        . = ALIGN(4);
        __data_end = .;
    } > RWDATA AT> IMAGE
    __data_load = LOADADDR(.data);

    .bss (NOLOAD) : ALIGN(4) {
        __bss_start = .;
        *(.bss .bss.* COMMON)
        . = ALIGN(4);
        __bss_end = .;
    } > RWDATA

    .vectors1 (NOLOAD) : ALIGN(512) {
        *(.vectors1)
        __heap_start = .;
    } > RWDATA

    .kept (NOLOAD) : {
        __kept_start = .;
        *(.kept)
        __kept_end = .;
    } > KEPT

    .stack0 (NOLOAD) : { . += LENGTH(STACK0); } > STACK0
    .stack1 (NOLOAD) : { . += LENGTH(STACK1); } > STACK1

    __stack_top_core0 = ORIGIN(STACK0) + LENGTH(STACK0);
    __stack_top_core1 = ORIGIN(STACK1) + LENGTH(STACK1);
    __image_end = LOADADDR(.data) + SIZEOF(.data);
    __rwdata_end = .;

    /DISCARD/ : { *(.ARM.exidx*) *(.ARM.extab*) *(.comment) *(.note*) }
}
