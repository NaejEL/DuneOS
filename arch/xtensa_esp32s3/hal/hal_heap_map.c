/*
 * The ESP32-S3's idle RAM (duneos/hal_heap_map.h, policy in duneos/heap_map.h).
 *
 * ESP-IDF v6.1.1 hands both regions to the allocator at medium priority, so they stay empty
 * until the main heap is full while every small resident block splits it. Here the 32 KB bank is
 * reserved at link time and added back first, and the 16 KB half of the data cache is reserved
 * and never added: it is read through the cache, so a stack or a DMA buffer there would fault
 * during a flash write. Every other chip gets the empty half at the end of the file.
 */

#include "duneos/hal_heap_map.h"

#include <errno.h>
#include <stdio.h>

#include "sdkconfig.h"

#if CONFIG_IDF_TARGET_ESP32S3

#include "duneos/heap_map.h"
#include "esp_heap_caps.h"
#include "esp_heap_caps_init.h"
#include "esp_idf_version.h"
#include "esp_memory_utils.h"
#include "heap_memory_layout.h"
#include "soc/soc.h"

#if ESP_IDF_VERSION != ESP_IDF_VERSION_VAL(6, 1, 1)
#error "hal_heap_map.c is verified against ESP-IDF 6.1.1 only. Before raising this, re-read components/heap/port/esp32s3/memory_layout.c (the region rows and the type priorities), heap_caps_init.c (that heap_caps_add_region_with_caps() still inserts at the head of the list), spi_flash/cache_utils.c (the stack check, which since 6.1 exists only with CONFIG_FREERTOS_TASK_CREATE_ALLOW_EXT_MEM) and soc.h (SOC_DRAM_*, SOC_DMA_*, SOC_DROM_LOW), then update the constants and this guard."
#endif

#define HEAP32_LOW  0x3FCF0000u
#define HEAP32_SIZE 0x8000u
#define POOL16_LOW  0x3C000000u
#define POOL16_SIZE 0x4000u

_Static_assert(SOC_MEMORY_TYPE_NO_PRIOS == HEAP_MAP_PRIOS, "region type priorities changed");
_Static_assert(SOC_DIRAM_DRAM_HIGH == HEAP32_LOW, "the main D/IRAM heap no longer ends at the 32 KB bank");
_Static_assert(SOC_DRAM_HIGH >= HEAP32_LOW + HEAP32_SIZE, "the 32 KB bank left the data RAM range");
_Static_assert(SOC_DMA_HIGH >= HEAP32_LOW + HEAP32_SIZE, "the 32 KB bank left the DMA range");
_Static_assert(SOC_DROM_LOW == POOL16_LOW, "the data cache window moved");

#if CONFIG_ESP32S3_DATA_CACHE_16KB
#define DCACHE_KB 16u
#elif CONFIG_ESP32S3_DATA_CACHE_32KB
#define DCACHE_KB 32u
#else
#define DCACHE_KB 64u
#endif

#ifdef CONFIG_SPIRAM
#define HAS_PSRAM true
#else
#define HAS_PSRAM false
#if CONFIG_ESP32S3_DATA_CACHE_16KB || CONFIG_ESP32S3_DATA_CACHE_32KB
SOC_RESERVE_MEMORY_REGION(HEAP32_LOW, HEAP32_LOW + HEAP32_SIZE, duneos_dram2);
#endif
#if CONFIG_ESP32S3_DATA_CACHE_16KB
SOC_RESERVE_MEMORY_REGION(POOL16_LOW, POOL16_LOW + POOL16_SIZE, duneos_dcache_pool);
#endif
#endif

#define F_PLAN_HEAP  (1u << 0)
#define F_PLAN_POOL  (1u << 1)
#define F_HEAP_OK    (1u << 2)
#define F_POOL_OK    (1u << 3)

static uint8_t     s_flags;
static const char *s_error;
static uint32_t    s_added_caps;

static const heap_map_window_t k_heap32 = { HEAP32_LOW, HEAP32_SIZE };
static const heap_map_window_t k_pool16 = { POOL16_LOW, POOL16_SIZE };

#define CANDIDATES_MAX 4

static size_t collect_rows(heap_map_row_t *rows)
{
    size_t n = 0;
    for (size_t i = 0; i < soc_memory_region_count; i++) {
        const soc_memory_region_t *r = &soc_memory_regions[i];
        heap_map_row_t row = {
            .start = (uint32_t)r->start,
            .size  = (uint32_t)r->size,
            .type  = soc_memory_types[r->type].name,
        };
        if (!heap_map_overlaps(&k_heap32, &row) && !heap_map_overlaps(&k_pool16, &row)) {
            continue;
        }
        for (int p = 0; p < HEAP_MAP_PRIOS; p++) {
            row.caps[p] = soc_memory_types[r->type].caps[p];
        }
        if (n == CANDIDATES_MAX) {
            return CANDIDATES_MAX + 1;
        }
        rows[n++] = row;
    }
    return n;
}

static bool in_heap32(const void *p)
{
    uintptr_t a = (uintptr_t)p;
    return a >= HEAP32_LOW && a < HEAP32_LOW + HEAP32_SIZE;
}

static const char *check_heap32(void)
{
    void *p = heap_caps_malloc(64, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    bool served = p && in_heap32(p);
    heap_caps_free(p);
    if (!served) {
        return "a 64 B internal request is not served by the 32 KB region";
    }
    void *d = heap_caps_malloc(64, MALLOC_CAP_DMA);
    bool dma = d && esp_ptr_dma_capable(d);
    heap_caps_free(d);
    return dma ? NULL : "a DMA request landed where DMA cannot reach";
}

static bool on_block(walker_heap_into_t heap, walker_block_info_t block, void *user)
{
    (void)block;
    if ((uintptr_t)heap.start < POOL16_LOW + POOL16_SIZE && (uintptr_t)heap.end > POOL16_LOW) {
        *(bool *)user = true;
        return false;
    }
    return true;
}

static const char *check_pool16(void)
{
    bool overlap = false;
    heap_caps_walk_all(on_block, &overlap);
    if (overlap) {
        return "an allocator heap overlaps the 16 KB cache region";
    }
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
    heap_map_row_t rows[CANDIDATES_MAX];
    size_t n = collect_rows(rows);

    heap_map_plan_t plan;
    int rc;
    if (n > CANDIDATES_MAX) {
        memset(&plan, 0, sizeof(plan));
        plan.reason = "too many region rows overlap the idle RAM windows";
        rc = -EINVAL;
    } else {
        heap_map_input_t in = {
            .chip           = HEAP_MAP_CHIP_ESP32S3,
            .dcache_kb      = DCACHE_KB,
            .psram          = HAS_PSRAM,
            .heap32         = k_heap32,
            .pool16         = k_pool16,
            .rows           = rows,
            .nrows          = n,
            .forbidden_caps = MALLOC_CAP_EXEC | MALLOC_CAP_RETENTION,
        };
        rc = heap_map_plan(&in, &plan);
    }
    if (rc == -ENOTSUP) {
        return;
    }
    if (rc != 0) {
        s_error = plan.reason;
        return;
    }

    if (plan.pool16) {
        s_flags |= F_PLAN_POOL;
        const char *bad = check_pool16();
        if (bad) {
            s_error = bad;
        } else {
            s_flags |= F_POOL_OK;
        }
    }
    if (plan.heap32) {
        s_flags |= F_PLAN_HEAP;
        if (heap_caps_add_region_with_caps(plan.heap32_caps, HEAP32_LOW,
                                           HEAP32_LOW + HEAP32_SIZE) != ESP_OK) {
            if (!s_error) s_error = "the allocator refused the 32 KB region";
            return;
        }
        s_added_caps = plan.heap32_caps[0];
        const char *bad = check_heap32();
        if (bad) {
            if (!s_error) s_error = bad;
        } else {
            s_flags |= F_HEAP_OK;
        }
    }
}

int hal_heap_map_pool(void **base, size_t *size)
{
    if (!(s_flags & F_POOL_OK)) {
        return -ENOTSUP;
    }
    if (base) *base = (void *)POOL16_LOW;
    if (size) *size = POOL16_SIZE;
    return 0;
}

uint32_t hal_heap_map_added_caps(uintptr_t start)
{
    if (s_added_caps && start >= HEAP32_LOW && start < HEAP32_LOW + HEAP32_SIZE) {
        return s_added_caps;
    }
    return 0;
}

int hal_heap_map_report(char *buf, size_t cap)
{
    if (s_error) {
        snprintf(buf, cap, "heap map check failed: %s", s_error);
        return -1;
    }
    if (!(s_flags & (F_PLAN_HEAP | F_PLAN_POOL))) {
        return 0;
    }
    const char *heap = (s_flags & F_HEAP_OK) ? "served first" : "off";
    if (s_flags & F_PLAN_POOL) {
        snprintf(buf, cap, "heap map: 32 KB region %#x %s, 16 KB pool %#x %u B",
                 (unsigned)HEAP32_LOW, heap, (unsigned)POOL16_LOW,
                 (s_flags & F_POOL_OK) ? (unsigned)POOL16_SIZE : 0u);
    } else {
        snprintf(buf, cap, "heap map: 32 KB region %#x %s, no 16 KB pool", (unsigned)HEAP32_LOW,
                 heap);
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

uint32_t hal_heap_map_added_caps(uintptr_t start)
{
    (void)start;
    return 0;
}

int hal_heap_map_report(char *buf, size_t cap)
{
    (void)buf; (void)cap;
    return 0;
}

#endif
