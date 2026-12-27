/* The emulated ESP32-S3's internal SRAM: code at its instruction address, data at its data address. */
ENTRY(bare_entry)
SECTIONS
{
    . = 0x40378000;
    .text : { *(.start.literal .literal .literal.*) *(.start) *(.text .text.*) *(.vectors) }
    . = 0x3FC98000;
    .data : { *(.rodata .rodata.*) *(.data .data.*) *(.bss .bss.*) *(COMMON) }
    bare_stack = 0x3FCD0000;
}
