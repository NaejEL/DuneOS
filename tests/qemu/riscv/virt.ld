/* QEMU loads the image where it runs, so .data needs no copy. Code has the first megabyte to itself: virt.c makes it the
 * only executable memory. */
MEMORY
{
    RAM (rwx) : ORIGIN = 0x80000000, LENGTH = 4M
}

ENTRY(_start)

SECTIONS
{
    .text : {
        KEEP(*(.entry))
        *(.text .text.*)
        *(.rodata .rodata.* .srodata .srodata.*)
        . = ALIGN(4);
        __init_array_start = .;
        KEEP(*(SORT(.init_array.*)))
        KEEP(*(.init_array))
        __init_array_end = .;
    } > RAM

    .data : ALIGN(0x100000) {
        *(.data .data.* .sdata .sdata.*)
    } > RAM

    .bss (NOLOAD) : ALIGN(16) {
        __bss_start = .;
        *(.bss .bss.* .sbss .sbss.* COMMON)
        . = ALIGN(16);
        __bss_end = .;
    } > RAM

    .stacks (NOLOAD) : ALIGN(64) {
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

    /DISCARD/ : { *(.comment) }
}
