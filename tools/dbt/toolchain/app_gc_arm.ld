/* Link script of an Arm DuneOS app (.dap): app_gc_xtensa.ld's roots and rules, without the Xtensa sections.
   Every output section is at VMA 0: the loader relocates at base + st_value. */
SECTIONS
{
  .text    0 : { *(.text .text.*) }
  .rodata  0 : { *(.rodata .rodata.*) }
  .data    0 : { KEEP(*(.data.__duneos_api_ptr)) *(.data .data.*) }
  .bss     0 : { KEEP(*(.bss.__duneos_api_ptr)) *(.bss .bss.*) *(COMMON) }
  .duneos_manifest 0 : { KEEP(*(.duneos_manifest)) }
  /DISCARD/ : { *(.ARM.exidx*) *(.ARM.extab*) *(.comment) *(.note*) }
}
