/* The DuneOS kernel on QEMU's Cortex-M33 machines: ../m33.ld with the RP2350's amount of RAM for the data and the heap,
 * a log ring, and the two file systems, which run_kernel.py loads at DISK, in RAM the kernel does not manage. */
MEMORY
{
    CODE (rx)  : ORIGIN = 0x10000000, LENGTH = 1M
    RAM  (rwx) : ORIGIN = 0x80000000, LENGTH = 512K
    DISK (rw)  : ORIGIN = 0x80100000, LENGTH = 2M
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
        *(.noinit)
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

    __disk_start = ORIGIN(DISK);
    __disk_end = ORIGIN(DISK) + LENGTH(DISK);

    /DISCARD/ : { *(.ARM.exidx*) *(.ARM.extab*) *(.comment) }
}
