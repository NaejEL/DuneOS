/*
 * chip_start_s3.c — the first C code of both cores of an ESP32-S3 without external RAM, in the place of ESP-IDF's
 * cpu_start.c. The bootloader leaves core 0 here with the image mapped and the caches on, core 1 in reset, the clock at
 * the bootloader's speed and the RTC watchdog running. The two caches are set up as Kconfig says; the clocks, the
 * flash's timing and the memory map are still ESP-IDF's functions, in the order it calls them.
 *
 * Chosen by DUNEOS_OWN_CHIP_START=1; ESP-IDF's file is the default, and the only one with external RAM, whose timing it
 * tunes first (CMakeLists.txt). This one does not run on a real ESP32-S3 yet.
 */
#include "sdkconfig.h"

#if DUNEOS_OWN_CHIP_START

#include "rtos_internal.h"

#include "boot_guard.h"

#include <string.h>

#include "bootloader_flash_config.h"
#include "bootloader_mem.h"
#include "dsched_xtensa.h"
#include "esp32s3/rom/cache.h"
#include "esp32s3/rom/ets_sys.h"
#include "esp_clk_internal.h"
#include "esp_cpu.h"
#include "esp_private/cache_err_int.h"
#include "esp_private/esp_clk_tree_common.h"
#include "esp_private/esp_mmu_map_private.h"
#include "esp_private/mspi_timing_tuning.h"
#include "esp_private/spi_flash_os.h"
#include "esp_rom_sys.h"
#include "esp_rtc_time.h"
#include "hal/cache_hal.h"
#include "hal/cache_ll.h"
#include "hal/cpu_utility_ll.h"
#include "hal/mmu_hal.h"
#include "soc/ext_mem_defs.h"
#include "soc/interrupts.h"
#include "soc/reset_reasons.h"
#include "soc/soc.h"

#define CORES 2u
#define MMU_PAGE 0x10000u       /* of the flash, as the bootloader maps it */

extern uint8_t _bss_start, _bss_end, _rtc_bss_start, _rtc_bss_end;
extern uint8_t _instruction_reserved_start, _instruction_reserved_end, _rodata_reserved_start, _rodata_reserved_end;
void rom_config_instruction_cache_mode(uint32_t size, uint8_t ways, uint8_t line);
void rom_config_data_cache_mode(uint32_t size, uint8_t ways, uint8_t line);

/* ESP-IDF's clock keeping reads it as g_startup_time: the RTC time of this start. */
uint64_t __wrap_g_startup_time;

static volatile bool s_core1_up;

/* errno and its like, before a core has a task. */
static uint8_t s_tls[CORES][64] __attribute__((aligned(16)));

static void IRAM_ATTR tls_start(unsigned core)
{
    uint32_t pointer;
    (void)dsched_xtensa_tls((uintptr_t)(s_tls[core] + sizeof s_tls[core]), &pointer);
    esp_cpu_set_threadptr((void *)pointer);
}

/* No source reaches this core until somebody asks for it. */
static void sources_off(void)
{
    for (int source = 0; source < ETS_MAX_INTR_SOURCE; source++) {
        esp_rom_route_intr_matrix(esp_cpu_get_core_id(), source, ETS_INVALID_INUM);
    }
}

/* The entries of the cache's map, 4 bytes for each page, that the code of the image takes. */
static inline __attribute__((always_inline)) uint32_t map_bytes(const uint8_t *from, const uint8_t *to)
{
    return ((uint32_t)(to - from) + MMU_PAGE - 1u) / MMU_PAGE * sizeof(uint32_t);
}

/* In internal RAM: the caches change size under this code. */
static void IRAM_ATTR __attribute__((noinline)) caches_start(void)
{
    const cache_bus_mask_t bus = cache_ll_l1_get_enabled_bus(0);
    cache_hal_disable(1, CACHE_TYPE_ALL);
    cache_ll_l1_enable_bus(1, bus);
    cache_hal_enable(1, CACHE_TYPE_ALL);
    const cache_hal_config_t cache = { .core_nums = CORES };
    cache_hal_init(&cache);
    const mmu_hal_config_t mmu = { .core_nums = CORES };
    mmu_hal_ctx_init(&mmu);

    rom_config_instruction_cache_mode(CONFIG_ESP32S3_INSTRUCTION_CACHE_SIZE, CONFIG_ESP32S3_ICACHE_ASSOCIATED_WAYS,
                                      CONFIG_ESP32S3_INSTRUCTION_CACHE_LINE_SIZE);
    Cache_Suspend_DCache();
    rom_config_data_cache_mode(CONFIG_ESP32S3_DATA_CACHE_SIZE, CONFIG_ESP32S3_DCACHE_ASSOCIATED_WAYS,
                               CONFIG_ESP32S3_DATA_CACHE_LINE_SIZE);
    Cache_Resume_DCache(0);
    const uint32_t code = map_bytes(&_instruction_reserved_start, &_instruction_reserved_end);
    Cache_Set_IDROM_MMU_Size(code, CACHE_DROM_MMU_MAX_END - code);
}

static void IRAM_ATTR __attribute__((noinline)) flash_timing_start(void)
{
    spi_flash_init_chip_state();
    mspi_timing_flash_tuning();
}

void IRAM_ATTR rtos_chip_start1(void)
{
    rtos_vectors_start();
    tls_start(1);
    ets_set_appcpu_boot_addr(0);
    bootloader_init_mem();
    esp_rom_install_channel_putc(1, NULL);
    esp_rom_install_channel_putc(2, NULL);
    cpu_utility_ll_enable_debug(1);
    cpu_utility_ll_enable_record(1);
    sources_off();
    esp_cache_err_int_init();
    s_core1_up = true;
    rtos_start_other_core();
}

static void core1_start(void)
{
    esp_cpu_unstall(1);
    cpu_utility_ll_enable_clock_and_reset_app_cpu();
    cpu_utility_ll_enable_clock_and_reset_app_cpu_int_matrix();
    ets_set_appcpu_boot_addr((uint32_t)rtos_chip_start1);
}

/* The entry of the image. */
void IRAM_ATTR rtos_chip_start0(void)
{
    memset(&_bss_start, 0, (size_t)(&_bss_end - &_bss_start));
    if (esp_rom_get_reset_reason(0) != RESET_REASON_CORE_DEEP_SLEEP) {
        memset(&_rtc_bss_start, 0, (size_t)(&_rtc_bss_end - &_rtc_bss_start));
    }
    boot_guard_first_lines();
    rtos_vectors_start();
    tls_start(0);
    caches_start();
    esp_rtc_init();
    esp_mspi_pin_init();
    bootloader_flash_update_id();
    flash_timing_start();
    esp_mmu_map_init();
    esp_mspi_pin_reserve();
    bootloader_init_mem();
    core1_start();

    Cache_Set_IDROM_MMU_Info(map_bytes(&_instruction_reserved_start, &_instruction_reserved_end) / sizeof(uint32_t),
                             map_bytes(&_rodata_reserved_start, &_rodata_reserved_end) / sizeof(uint32_t),
                             (uint32_t)&_rodata_reserved_start, (uint32_t)&_rodata_reserved_end, 0, 0);
#if CONFIG_ESP32S3_DATA_CACHE_16KB
    /* The hardware's smallest is 32 KB: half of it is held as plain memory, which the kernel's heap takes. */
    Cache_Invalidate_DCache_All();
    Cache_Occupy_Addr(SOC_DROM_LOW, 0x4000);
#endif
    esp_clk_tree_initialize();
    esp_clk_init();
    esp_perip_clk_init();
    __wrap_g_startup_time = esp_rtc_get_time_us();
    sources_off();
    esp_cache_err_int_init();
    while (!s_core1_up) {
        esp_rom_delay_us(100);
    }
    rtos_start_core();
}

#endif
