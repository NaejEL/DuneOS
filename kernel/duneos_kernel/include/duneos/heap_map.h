#pragma once

/*
 * What becomes of the two pieces of internal RAM that the ESP32-S3's data cache leaves free (ADR 008, RAM-05). Two
 * conditions, usable in #if: the heap's table (arch/xtensa_esp32s3/hal/heap_esp32s3.h) and the /tmp pool
 * (hal_heap_map.c) must agree on them.
 *
 * The 32 KB bank is there with a cache of 16 or 32 KB. It is served first on a board without PSRAM; with PSRAM the
 * board run of the T-Embed lost 3.4 to 4.0 KB of internal memory that way, under ESP-IDF's allocator.
 */
#define HEAP_MAP_BANK_FIRST(dcache_kb, psram) ((dcache_kb) <= 32 && !(psram))

/* The 16 KB half of the data cache, with a cache of 16 KB. It is read through that cache: never the allocator's, a
 * stack, a DMA buffer or an interrupt's datum there would fault during a flash write. */
#define HEAP_MAP_HAS_POOL(dcache_kb, psram)   ((dcache_kb) == 16 && !(psram))
