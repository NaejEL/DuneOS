/*
 * A program that lives in the ESP32-S3's internal SRAM only. The same SRAM is seen at 0x3FC88000 for data and at
 * 0x40378000 for code; it is cut in two here. Nothing is loaded at or above 0x3FCD7E00: the ROM's loader keeps its
 * buffers, its stacks and its data there while it loads.
 */
ENTRY(image_entry)

MEMORY
{
    iram (rwx) : org = 0x40378000, len = 0x18000
    dram (rw)  : org = 0x3FCA0000, len = 0x37E00
}

SECTIONS
{
    .text :
    {
        KEEP(*(.iram1.dsched_vectors))
        *(.iram1.start)
        *(.iram1 .iram1.*)
        *(.literal .literal.* .text .text.*)
        . = ALIGN(4);
    } > iram

    .data :
    {
        *(.rodata .rodata.*)
        . = ALIGN(4);
        image_ctors = .;
        KEEP(*(SORT_BY_INIT_PRIORITY(.init_array.*)))
        KEEP(*(.init_array .ctors .ctors.*))
        image_ctors_end = .;
        *(.data .data.*)
        . = ALIGN(4);
    } > dram

    .bss (NOLOAD) :
    {
        . = ALIGN(16);
        image_bss = .;
        *(.bss .bss.* COMMON)
        . = ALIGN(16);
        image_bss_end = .;
        *(.noinit .noinit.*)
        . = ALIGN(16);
        image_heap = .;
    } > dram
    image_heap_end = ORIGIN(dram) + LENGTH(dram);

    /DISCARD/ : { *(.xt.prop .xt.prop.* .xt.lit .xt.lit.* .xtensa.info .eh_frame .comment) }
}
