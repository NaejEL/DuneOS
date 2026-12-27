#pragma once

/*
 * The ESP32-P4's memory for the heap (duneos/dheap_regions.h), in the order it is used. Addresses: ESP32-P4 Technical
 * Reference Manual, "System and memory".
 *
 * The includer defines P4_L2_CACHE (bytes), P4_REV3 (0: silicon before v3.0, whose cache is at the other end) and
 * P4_MEMPROT.
 */

#include "duneos/dheap_regions.h"

#define P4_ANY  (DHEAP_DEFAULT | DHEAP_32BIT | DHEAP_8BIT | DHEAP_INTERNAL)
#if P4_MEMPROT
#define P4_CODE 0u
#else
#define P4_CODE DHEAP_EXEC
#endif

#define P4_SRAM     0x4FF00000u
#define P4_SRAM_END 0x4FFC0000u
#define P4_LP_RAM   0x50108000u
#define P4_LP_END   0x50110000u
#define P4_SPM      0x30100000u         /* 8 KB next to the cores, out of reach of the DMA and of vector loads */
#define P4_SPM_END  0x30102000u

/* The ROM's two stacks are below its variables; from there to the end of that half the memory is free once the
 * scheduler runs. The sleep hardware can save what is below 0x4FF40000 whatever the cache takes. */
#if P4_REV3
#define P4_LOW         (P4_SRAM + P4_L2_CACHE)
#define P4_BOOT_STACKS 0x4FFBAFC0u
#define P4_ROM_END     P4_SRAM_END
#else
#define P4_LOW         P4_SRAM
#define P4_BOOT_STACKS 0x4FF3AFC0u
#define P4_ROM_END     0x4FF40000u
#endif

#define P4_MAIN  P4_ANY | DHEAP_DMA | P4_CODE
#define P4_KEPT  { { P4_MAIN | DHEAP_SIMD | DHEAP_RETENTION, 0, 0 } }

/* The low half is used up first, so that the 384 KB above it stay in one piece. ESP-IDF keeps the low half for last, for
 * the sleep that turns the cache off and saves registers there: a kernel that uses that sleep has to take its memory at boot. */
static const dheap_span_t HEAP_SPANS[] = {
    { P4_LOW, P4_BOOT_STACKS, P4_KEPT, false },
    { P4_BOOT_STACKS, P4_ROM_END, P4_KEPT, true },
#if !P4_REV3
    { P4_ROM_END, P4_SRAM_END - P4_L2_CACHE, { { P4_MAIN | DHEAP_SIMD, 0, 0 } }, true },
#endif
    { P4_LP_RAM, P4_LP_END, { { DHEAP_RTCRAM, 0, P4_ANY | P4_CODE } }, false },
    { P4_SPM, P4_SPM_END, { { DHEAP_SPM, 0, P4_ANY } }, false },
};
