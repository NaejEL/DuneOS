/*
 * hal_cache.c — the ESP32-S3's caches over the flash and the PSRAM, by address: what a CPU wrote
 * goes to the memory, what the memory got is read again. The answer to esp_cache_msync, for the
 * kernel and for ESP-IDF's drivers (arch.cmake, --wrap).
 */
#include <stdbool.h>
#include <stdint.h>

#include "duneos/osal.h"
#include "sdkconfig.h"
#include "esp_cache.h"
#include "ll_idf.h"
#include "hal/cache_ll.h"

/* The two operations share the cache's address and size registers. */
static osal_spinlock_t s_lock = OSAL_SPINLOCK_INIT;

#define CHUNK 4096u      /* interrupts wait for one chunk at most */

/* The answers are ESP-IDF 6.1.1's, for every address and flag: its drivers test them. A range outside
 * the caches, internal RAM above all, is ESP_ERR_NOT_SUPPORTED, which they take for done. */
esp_err_t __wrap_esp_cache_msync(void *addr, size_t n, int flags)
{
    uintptr_t a = (uintptr_t)addr;
    const bool to_cpu = flags & ESP_CACHE_MSYNC_FLAG_DIR_M2C, code = flags & ESP_CACHE_MSYNC_FLAG_TYPE_INST;
    const bool any_place = flags & ESP_CACHE_MSYNC_FLAG_UNALIGNED;
    uint32_t end, level, id;
    if (a == 0 || __builtin_add_overflow((uint32_t)a, (uint32_t)n, &end) ||
        (to_cpu && (flags & ESP_CACHE_MSYNC_FLAG_DIR_C2M)) || (code && (flags & ESP_CACHE_MSYNC_FLAG_TYPE_DATA)))
        return ESP_ERR_INVALID_ARG;
    if (!cache_ll_vaddr_to_cache_level_id(a, n, &level, &id))
        return ESP_ERR_NOT_SUPPORTED;
    const uintptr_t line = code ? CONFIG_ESP32S3_INSTRUCTION_CACHE_LINE_SIZE : CONFIG_ESP32S3_DATA_CACHE_LINE_SIZE;
    if ((!any_place && ((a | n) & (line - 1))) || (to_cpu && any_place) || (!to_cpu && code))
        return ESP_ERR_INVALID_ARG;
    if (n) {
        n = ((a & (line - 1)) + n + line - 1) & ~(line - 1);
        a &= ~(line - 1);
    }
    for (size_t c; n; n -= c, a += c) {
        c = n < CHUNK ? n : CHUNK;
        osal_critical_enter_safe(&s_lock);
        if (!to_cpu)
            cache_ll_writeback_addr(CACHE_LL_LEVEL_EXT_MEM, CACHE_TYPE_DATA, CACHE_LL_ID_ALL, a, c);
        if (to_cpu || (flags & ESP_CACHE_MSYNC_FLAG_INVALIDATE))
            cache_ll_invalidate_addr(CACHE_LL_LEVEL_EXT_MEM, CACHE_TYPE_ALL, CACHE_LL_ID_ALL, a, c);
        osal_critical_exit_safe(&s_lock);
    }
    return ESP_OK;
}
