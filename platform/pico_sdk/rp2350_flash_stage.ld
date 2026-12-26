/* The flash image: the stage of arch/arm_cortex_m/stage1.S, then the SRAM image as a payload
 * on a 4 kB boundary. The stage and the IMAGE_DEF sit in the first 4 kB (§5.9.5). */
MEMORY
{
    FLASH (rx) : ORIGIN = 0x10000000, LENGTH = 16M
}

SECTIONS
{
    .stage1_vectors : { KEEP(*(.stage1_vectors)) } > FLASH
    .stage1_imagedef : { KEEP(*(.stage1_imagedef)) } > FLASH
    .stage1_text : { *(.stage1_text) } > FLASH
    .payload : ALIGN(4096) {
        __payload_start = .;
        KEEP(*(.payload))
        . = ALIGN(4);
        __payload_end = .;
    } > FLASH
}
