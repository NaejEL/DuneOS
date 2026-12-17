/* Link script of an Xtensa DuneOS app (.dap), used with
   `ld -r --gc-sections --require-defined=app_main -T`.
   Roots: app_main, the manifest section and __duneos_api_ptr (KEEP, never -u:
   -u would make it an undefined import in an app that links no libdune wrapper,
   and symcheck refuses that).
   Every output section is at VMA 0: the loader relocates at base + st_value, so
   a non-zero sh_addr would be added twice.
   .xt.lit and .xt.prop keep these exact names: STRIP_SECTIONS matches them whole.
   Literals stay interleaved with their code, in input order. */
SECTIONS
{
  .text    0 : { *(.literal .literal.* .text .text.*) } =0
  .rodata  0 : { *(.rodata .rodata.*) }
  .data    0 : { KEEP(*(.data.__duneos_api_ptr)) *(.data .data.*) }
  .bss     0 : { KEEP(*(.bss.__duneos_api_ptr)) *(.bss .bss.*) *(COMMON) }
  .duneos_manifest 0 : { KEEP(*(.duneos_manifest)) }
  .xt.lit  0 : { *(.xt.lit .xt.lit.*) }
  .xt.prop 0 : { *(.xt.prop .xt.prop.*) }
}
