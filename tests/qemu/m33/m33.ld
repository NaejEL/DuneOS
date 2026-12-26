/* SCHED-02 B2: the link of the QEMU test images on MPS2 AN505 and AN521. The vectors and the code sit in the
 * secure alias of the code SRAM, where the CPU reads its first table (INITSVTOR0 = 0x10000000); the data, the
 * stacks and the objects the cores share sit in "mps.ram" (0x80000000), which is plain RAM to QEMU, so the
 * exclusive instructions of the lock reach a real memory. */
MEMORY
{
    CODE (rx)  : ORIGIN = 0x10000000, LENGTH = 1M
    RAM  (rwx) : ORIGIN = 0x80000000, LENGTH = 4M
}

ENTRY(Reset_Handler)

SECTIONS
{
    .text : {
        KEEP(*(.vectors0))
        . = ALIGN(512);
        KEEP(*(.vectors1))
        *(.text .text.*)
        *(.rodata .rodata.*)
        . = ALIGN(4);
        __init_array_start = .;
        KEEP(*(SORT(.init_array.*)))
        KEEP(*(.init_array))
        __init_array_end = .;
    } > CODE

    .data : ALIGN(16) {
        __data_start = .;
        *(.data .data.*)
        . = ALIGN(16);
        __data_end = .;
    } > RAM AT > CODE
    __data_load = LOADADDR(.data);

    .bss (NOLOAD) : ALIGN(16) {
        __bss_start = .;
        *(.bss .bss.* COMMON)
        . = ALIGN(16);
        __bss_end = .;
    } > RAM

    .stacks (NOLOAD) : ALIGN(16) {
        . = ALIGN(8);
        __stack_bottom_core0 = .;
        . += 4096;
        __stack_top_core0 = .;
        __stack_bottom_core1 = .;
        . += 4096;
        __stack_top_core1 = .;
    } > RAM

    .heap (NOLOAD) : ALIGN(16) {
        __heap_start = .;
        . = ORIGIN(RAM) + LENGTH(RAM);
        __heap_end = .;
    } > RAM

    /DISCARD/ : { *(.ARM.exidx*) *(.ARM.extab*) *(.comment) }
}
