/*
 * duneos/heap_map.h: which idle RAM of the ESP32-S3 goes where (RAM-05), and that the heap's own table for that chip
 * (arch/xtensa_esp32s3/hal/heap_esp32s3.h) agrees with it for the cache and the PSRAM this file is built for.
 */
#include <stdint.h>

#define S3_MEMPROT   0
#define S3_ROM_USB   0
#define S3_BLUETOOTH 0
#include "heap_esp32s3.h"
#include "tassert.h"

#define BANK 0x3FCF0000u
#define POOL 0x3C000000u
#define COUNT(a) (sizeof(a) / sizeof((a)[0]))

int main(void)
{
    CHECK(HEAP_MAP_BANK_FIRST(16, 0) && HEAP_MAP_BANK_FIRST(32, 0));
    CHECK(!HEAP_MAP_BANK_FIRST(64, 0) && !HEAP_MAP_BANK_FIRST(16, 1));
    CHECK(HEAP_MAP_HAS_POOL(16, 0) && !HEAP_MAP_HAS_POOL(32, 0) && !HEAP_MAP_HAS_POOL(16, 1));

    unsigned banks = 0;
    for (size_t i = 0; i < COUNT(HEAP_SPANS); i++) {
        const dheap_span_t *s = &HEAP_SPANS[i];
        CHECK(s->end <= POOL || s->start >= POOL + 0x4000u);       /* read through the cache: never the heap's */
        if (s->start != BANK) continue;
        banks++;
        uint32_t all = s->caps.level[0] | s->caps.level[1] | s->caps.level[2];
        CHECK_INT(s->end - s->start, 0x8000);
        CHECK(!(all & (DHEAP_EXEC | DHEAP_RETENTION)));
        CHECK((all & DHEAP_DMA) && (all & DHEAP_INTERNAL));
        CHECK_INT(i == 0 && s->caps.level[0] != 0, HEAP_MAP_BANK_FIRST(S3_DCACHE_KB, S3_PSRAM));
    }
    CHECK_INT(banks, S3_DCACHE_KB <= 32);
    return t_report("test_heap_map");
}
