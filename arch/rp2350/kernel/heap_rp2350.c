/*
 * The RP2350's memory for the kernel's heap: the chip's table less the image. Nothing of the start is in it: the boot
 * ROM, the reset code and core 1's start use the interrupt stacks, and the idle tasks' stacks are the image's own.
 */
#include "heap_rp2350.h"

#include "duneos_posix.h"

extern uint8_t __data_start[], __heap_start[], __kept_start[], __kept_end[];

bool duneos_posix_heap_start(void)
{
    dheap_hole_t image[] = { { (uintptr_t)__data_start, (uintptr_t)__heap_start }, { (uintptr_t)__kept_start, (uintptr_t)__kept_end } };
    dheap_piece_t piece[DHEAP_REGIONS_MAX];
    unsigned n = dheap_plan(HEAP_SPANS, sizeof(HEAP_SPANS) / sizeof(HEAP_SPANS[0]), image, sizeof(image) / sizeof(image[0]),
                            piece, DHEAP_REGIONS_MAX);
    if (n > DHEAP_REGIONS_MAX) return false;
    while (n--) if (!dheap_regions_add(&piece[n])) return false;
    return true;
}
