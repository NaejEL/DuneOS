#include <stdint.h>

/* 5.9.5.2: the minimum RISC-V IMAGE_DEF. The family id of the UF2 file already makes the boot ROM restart on the RISC-V
 * cores; this block makes it accept the image there. Neither is kept: a power cycle is back on Arm. */
__attribute__((section(".imagedef"), used))
const uint32_t rv_imagedef[5] = {
    0xffffded3u, /* PICOBIN_BLOCK_MARKER_START */
    0x11010142u, /* IMAGE_TYPE item: EXE, RISC-V, RP2350 */
    0x000001ffu, /* LAST item, one word */
    0x00000000u, /* the block loop is this block alone */
    0xab123579u, /* PICOBIN_BLOCK_MARKER_END */
};
