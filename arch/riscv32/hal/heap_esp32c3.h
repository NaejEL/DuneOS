#pragma once

/*
 * The ESP32-C3's memory for the heap (duneos/dheap_regions.h), in the order it is used. Addresses: ESP32-C3 Technical
 * Reference Manual, 3.3.2. The includer defines C3_MEMPROT.
 */

#include "duneos/dheap_regions.h"

#define C3_ANY  (DHEAP_DEFAULT | DHEAP_32BIT | DHEAP_8BIT | DHEAP_INTERNAL | DHEAP_DMA)
#if C3_MEMPROT
#define C3_CODE 0u
#else
#define C3_CODE DHEAP_EXEC
#endif

#define C3_SRAM        0x3FC80000u      /* also at C3_SRAM_CODE for code */
#define C3_SRAM_CODE   0x40380000u
#define C3_KEPT        0x3FCC0000u      /* from here on the sleep hardware can save it */
#define C3_BOOT_STACK  0x3FCDC710u
#define C3_SRAM_END    0x3FCE0000u
#define C3_RTC         0x50000000u
#define C3_RTC_END     0x50002000u

#define C3_KEPT_CAPS   { { DHEAP_RETENTION, C3_ANY | C3_CODE, 0 } }

static const dheap_span_t HEAP_SPANS[] = {
    { C3_SRAM, C3_KEPT, { { C3_ANY | C3_CODE, 0, 0 } }, false },
    { C3_KEPT, C3_BOOT_STACK, C3_KEPT_CAPS, false },
    { C3_BOOT_STACK, C3_SRAM_END, C3_KEPT_CAPS, true },
    { C3_RTC, C3_RTC_END, { { DHEAP_RTCRAM, 0, C3_ANY | C3_CODE } }, false },
};
