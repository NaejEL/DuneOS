#include <stdint.h>

/* §5.9.5.1: the minimum Arm IMAGE_DEF, 20 bytes, found by the boot ROM in the first 4 kB of a
 * flash image or anywhere in a RAM image. With no entry point item the ROM takes the vector
 * table at the start of the image. */
__attribute__((section(".imagedef"), used))
const uint32_t arm_imagedef[5] = {
    0xffffded3u, /* PICOBIN_BLOCK_MARKER_START */
    0x10210142u, /* IMAGE_TYPE item: EXE, Secure, Arm, RP2350 */
    0x000001ffu, /* LAST item, one word */
    0x00000000u, /* the block loop is this block alone */
    0xab123579u, /* PICOBIN_BLOCK_MARKER_END */
};
