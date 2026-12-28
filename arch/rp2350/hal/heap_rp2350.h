#pragma once

/*
 * The RP2350's memory for the heap (duneos/dheap_regions.h), in the order it is used. Addresses: RP2350 datasheet, 2.2.3
 * "SRAM" and 4.2. All of it is alike: bytes, code and every DMA channel, for both cores.
 */

#include "duneos/dheap_regions.h"

#define RP2350_ANY       (DHEAP_DEFAULT | DHEAP_INTERNAL | DHEAP_8BIT | DHEAP_32BIT | DHEAP_DMA | DHEAP_EXEC)

#define RP2350_SRAM      0x20000000u    /* banks 0 to 7, addressed as one */
#define RP2350_KEPT      0x2007D000u    /* what outlives a reset sits here, at an address every image shares */
#define RP2350_SRAM_END  0x20080000u    /* banks 8 and 9 are the interrupt stacks of core 0 and core 1, for good */

/* What the kept part leaves goes first: it is small, and the large blocks then have the main piece whole. */
static const dheap_span_t HEAP_SPANS[] = {
    { RP2350_KEPT, RP2350_SRAM_END, { { RP2350_ANY, 0, 0 } }, false },
    { RP2350_SRAM, RP2350_KEPT, { { RP2350_ANY, 0, 0 } }, false },
};
