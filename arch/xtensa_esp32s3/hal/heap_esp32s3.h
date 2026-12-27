#pragma once

/*
 * The ESP32-S3's memory for the heap (duneos/dheap_regions.h), in the order it is used. Addresses: ESP32-S3 Technical
 * Reference Manual, 4.3.2, and the symbols of the ROM (esp32s3_rev0_rom.elf) for what the ROM keeps.
 *
 * The includer defines S3_DCACHE_KB (16, 32 or 64), S3_PSRAM, S3_MEMPROT, S3_ROM_USB and S3_BLUETOOTH (0 or 1).
 */

#include "duneos/dheap_regions.h"
#include "duneos/heap_map.h"

#define S3_ANY   (DHEAP_DEFAULT | DHEAP_32BIT | DHEAP_8BIT | DHEAP_INTERNAL)
#if S3_MEMPROT
#define S3_CODE  0u
#else
#define S3_CODE  DHEAP_EXEC
#endif

#define S3_SRAM        0x3FC88000u      /* also at S3_SRAM_CODE for code */
#define S3_SRAM_CODE   0x40378000u
#define S3_BOOT_STACKS 0x3FCE9710u      /* the ROM's two stacks, on which both cores start */
#define S3_SRAM_END    0x3FCF0000u
#define S3_BANK        0x3FCF0000u      /* 32 KB that a data cache of up to 32 KB leaves free */
#define S3_BANK_END    0x3FCF8000u
#define S3_RTC_FAST    0x600FE000u
#define S3_RTC_END     0x60100000u

/* The ROM's variables, the last 4.5 KB of the SRAM. Two parts have no user in an image without Bluetooth and
 * without the ROM's USB console: the USB driver (usb_*, cdc_acm_*, dfu_*) and the Bluetooth controller's interface. */
#define S3_ROM_USB_DATA 0x3FCEEE34u
#define S3_ROM_DATA     0x3FCEF130u
#define S3_ROM_BT_DATA  0x3FCEF958u
#define S3_ROM_BT_END   0x3FCEFFACu

#define S3_MAIN { { S3_ANY | DHEAP_DMA | DHEAP_RETENTION | DHEAP_SIMD | S3_CODE, 0, 0 } }

/* The bank is served first on a board without PSRAM, where the small blocks that stay for ever then leave the main
 * memory whole (ADR 008, RAM-05). The part of the data cache a 16 KB cache frees, 0x3C000000, is not here: it
 * is read through the cache, so it can hold neither a stack nor a DMA buffer. */
static const dheap_span_t HEAP_SPANS[] = {
#if HEAP_MAP_BANK_FIRST(S3_DCACHE_KB, S3_PSRAM)
    { S3_BANK, S3_BANK_END, { { S3_ANY | DHEAP_DMA | DHEAP_SIMD, 0, 0 } }, false },
#endif
    { S3_ROM_BT_DATA, S3_SRAM_END, S3_MAIN, false },
    { S3_SRAM, S3_BOOT_STACKS, S3_MAIN, false },
    { S3_BOOT_STACKS, S3_ROM_BT_DATA, S3_MAIN, true },
#if S3_DCACHE_KB <= 32 && S3_PSRAM
    { S3_BANK, S3_BANK_END, { { 0, S3_ANY | DHEAP_DMA | DHEAP_SIMD, 0 } }, false },
#endif
    { S3_RTC_FAST, S3_RTC_END, { { DHEAP_RTCRAM, 0, S3_ANY | S3_CODE } }, false },
};

static const dheap_hole_t HEAP_ROM_HOLES[] = {
#if S3_ROM_USB
    { S3_ROM_USB_DATA, S3_ROM_DATA },
#endif
    { S3_ROM_DATA, S3_ROM_BT_DATA },
#if S3_BLUETOOTH
    { S3_ROM_BT_DATA, S3_ROM_BT_END },
#endif
    { S3_ROM_BT_END, S3_SRAM_END },
};
