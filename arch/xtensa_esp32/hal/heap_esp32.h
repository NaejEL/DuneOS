#pragma once

/*
 * The ESP32's memory for the heap (duneos/dheap_regions.h), in the order it is used. Data RAM first; the part that
 * also takes code last, so that code still finds room. Addresses: ESP32 Technical Reference Manual, 1.3.2.
 */

#include "duneos/dheap_regions.h"

#define ESP32_CODE (DHEAP_EXEC | DHEAP_32BIT)
#define ESP32_DATA (DHEAP_8BIT | DHEAP_DMA | DHEAP_INTERNAL | DHEAP_DEFAULT)

/* The ROM's variables between 0x3FFAE000 and 0x3FFAE6E0: C library, radio, flash. The upper part belongs to its
 * SDIO slave loader (slc_* and sip_*), which only the ROM's own start-up runs. */
#define ESP32_ROM_LOW      0x3FFAE000u
#define ESP32_ROM_LOW_END  0x3FFAE2A0u
#define ESP32_DRAM_END     0x3FFE0000u
/* What the ROM's functions keep for each core. The stacks of the start-up are after each. */
#define ESP32_ROM_PRO_END  0x3FFE0440u
#define ESP32_ROM_APP      0x3FFE3F20u
#define ESP32_ROM_APP_END  0x3FFE4350u
#define ESP32_SRAM1_END    0x40000000u
#define ESP32_IRAM         0x40080000u
#define ESP32_IRAM_END     0x400A0000u  /* 0x400A0000 on is the same memory as 0x3FFE0000 to 0x40000000, backwards */

static const dheap_span_t HEAP_SPANS[] = {
    { ESP32_ROM_LOW, ESP32_DRAM_END, { { DHEAP_8BIT | DHEAP_DEFAULT, DHEAP_INTERNAL | DHEAP_DMA | DHEAP_32BIT, 0 } }, false },
    { ESP32_DRAM_END, ESP32_SRAM1_END, { { 0, ESP32_DATA, ESP32_CODE } }, true },
    { ESP32_IRAM, ESP32_IRAM_END, { { DHEAP_INTERNAL | ESP32_CODE, 0, 0 } }, false },
};

/* What is taken whatever the image is; the linker script and hal_exec_ram.c add theirs. */
static const dheap_hole_t HEAP_ROM_HOLES[] = {
    { ESP32_ROM_LOW, ESP32_ROM_LOW_END },
    { ESP32_DRAM_END, ESP32_ROM_PRO_END },
    { ESP32_ROM_APP, ESP32_ROM_APP_END },
};
