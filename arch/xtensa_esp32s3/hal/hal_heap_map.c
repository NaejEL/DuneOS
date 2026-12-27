/*
 * The ESP32-S3's idle RAM (duneos/hal_heap_map.h, conditions in duneos/heap_map.h). The 32 KB bank is a row of the
 * heap's own table (heap_esp32s3.h); here the start checks that it serves, and tries the 16 KB half of the data
 * cache, which the heap never sees and /tmp gets. Every other chip gets the empty half at the end of the file.
 */

#include "duneos/hal_heap_map.h"

#include <errno.h>
#include <stdio.h>

#include "sdkconfig.h"

#if CONFIG_IDF_TARGET_ESP32S3

#include "duneos/heap_map.h"
#include "esp_heap_caps.h"
#include "esp_idf_version.h"
#include "esp_memory_utils.h"
#include "soc/soc.h"

#if ESP_IDF_VERSION != ESP_IDF_VERSION_VAL(6, 1, 1)
#error "hal_heap_map.c is verified against ESP-IDF 6.1.1 only. Before raising this, re-read soc.h (SOC_DRAM_*, SOC_DMA_*, SOC_DROM_LOW), the cache set-up of the 16 KB data cache (esp_system/port/soc/esp32s3) and spi_flash/cache_utils.c (the stack check, which since 6.1 exists only with CONFIG_FREERTOS_TASK_CREATE_ALLOW_EXT_MEM)."
#endif

#define HEAP32_LOW  0x3FCF0000u
#define HEAP32_SIZE 0x8000u
#define POOL16_LOW  0x3C000000u
#define POOL16_SIZE 0x4000u

_Static_assert(SOC_DIRAM_DRAM_HIGH == HEAP32_LOW, "the main D/IRAM heap no longer ends at the 32 KB bank");
_Static_assert(SOC_DRAM_HIGH >= HEAP32_LOW + HEAP32_SIZE, "the 32 KB bank left the data RAM range");
_Static_assert(SOC_DMA_HIGH >= HEAP32_LOW + HEAP32_SIZE, "the 32 KB bank left the DMA range");
_Static_assert(SOC_DROM_LOW == POOL16_LOW, "the data cache window moved");

#if CONFIG_ESP32S3_DATA_CACHE_16KB
#define DCACHE_KB 16
#elif CONFIG_ESP32S3_DATA_CACHE_32KB
#define DCACHE_KB 32
#else
#define DCACHE_KB 64
#endif
#ifdef CONFIG_SPIRAM
#define HAS_PSRAM 1
#else
#define HAS_PSRAM 0
#endif

static const char *s_error;
static bool        s_pool_ok;

static const char *check_heap32(void)
{
    void *p = heap_caps_malloc(64, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    bool served = p && (uintptr_t)p - HEAP32_LOW < HEAP32_SIZE;
    heap_caps_free(p);
    if (!served) {
        return "a 64 B internal request is not served by the 32 KB region";
    }
    void *d = heap_caps_malloc(64, MALLOC_CAP_DMA);
    bool dma = d && esp_ptr_dma_capable(d);
    heap_caps_free(d);
    return dma ? NULL : "a DMA request landed where DMA cannot reach";
}

static const char *check_pool16(void)
{
    volatile uint32_t *w = (volatile uint32_t *)POOL16_LOW;
    const size_t words = POOL16_SIZE / sizeof(uint32_t);
    for (size_t i = 0; i < words; i++) {
        w[i] = (uint32_t)(i * 2654435761u) ^ 0xA5C3u;
    }
    for (size_t i = 0; i < words; i++) {
        if (w[i] != ((uint32_t)(i * 2654435761u) ^ 0xA5C3u)) {
            return "the 16 KB cache region does not read back what was written";
        }
    }
    return NULL;
}

void hal_heap_map_init(void)
{
    if (HEAP_MAP_HAS_POOL(DCACHE_KB, HAS_PSRAM)) {
        s_error = check_pool16();
        s_pool_ok = !s_error;
    }
    if (HEAP_MAP_BANK_FIRST(DCACHE_KB, HAS_PSRAM)) {
        const char *bad = check_heap32();
        if (!s_error) s_error = bad;
    }
}

int hal_heap_map_pool(void **base, size_t *size)
{
    if (!s_pool_ok) {
        return -ENOTSUP;
    }
    if (base) *base = (void *)POOL16_LOW;
    if (size) *size = POOL16_SIZE;
    return 0;
}

int hal_heap_map_report(char *buf, size_t cap)
{
    if (s_error) {
        snprintf(buf, cap, "heap map check failed: %s", s_error);
        return -1;
    }
    if (!HEAP_MAP_BANK_FIRST(DCACHE_KB, HAS_PSRAM)) {
        return 0;
    }
    if (s_pool_ok) {
        snprintf(buf, cap, "heap map: 32 KB region %#x served first, 16 KB pool %#x %u B", HEAP32_LOW, POOL16_LOW, POOL16_SIZE);
    } else {
        snprintf(buf, cap, "heap map: 32 KB region %#x served first, no 16 KB pool", HEAP32_LOW);
    }
    return 1;
}

#else

void hal_heap_map_init(void) {}

int hal_heap_map_pool(void **base, size_t *size)
{
    (void)base; (void)size;
    return -ENOTSUP;
}

int hal_heap_map_report(char *buf, size_t cap)
{
    (void)buf; (void)cap;
    return 0;
}

#endif
