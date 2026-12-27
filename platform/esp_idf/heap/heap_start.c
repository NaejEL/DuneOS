/*
 * What the chip has for the heap at the start: its table (arch/.../heap_<chip>.h) less what the image and the ROM
 * take. ESP-IDF's start-up runs init_heap() on core 0 once the other core has left the ROM, whose start clears that
 * memory; a start-up of our own calls heap_caps_init(). Nothing allocates before it. heap_caps_enable_nonos_stack_heaps()
 * is called from the first task when both cores have left their start-up stacks.
 */
#include <stdint.h>

#include "sdkconfig.h"
#include "esp_heap_caps_init.h"
#include "esp_log.h"
#include "esp_private/startup_internal.h"
#include "heap_memory_layout.h"
#include "soc/soc.h"

#include "duneos/dheap_regions.h"

extern int _iram_start, _iram_end;

#if CONFIG_IDF_TARGET_ESP32

#include "heap_esp32.h"

extern int _data_start, _heap_start;
_Static_assert(ESP32_ROM_LOW == SOC_DRAM_LOW && ESP32_DRAM_END == SOC_DIRAM_DRAM_LOW && ESP32_SRAM1_END == SOC_DIRAM_DRAM_HIGH &&
               ESP32_IRAM == SOC_IRAM_LOW && ESP32_IRAM_END == SOC_DIRAM_IRAM_LOW, "the ESP32's memory map changed");
#if CONFIG_ESP_SYSTEM_ESP32_SRAM1_REGION_AS_IRAM || CONFIG_ESP32_MEMMAP_TRACEMEM
#error "heap_esp32.h gives the whole of SRAM1 to the heap"
#endif
#define IMAGE_HOLES { (uintptr_t)&_data_start, (uintptr_t)&_heap_start }, { (uintptr_t)&_iram_start, (uintptr_t)&_iram_end }
#define ROM_HOLES   0
static unsigned rom_holes(dheap_hole_t *out) { (void)out; return 0; }

#elif CONFIG_IDF_TARGET_ESP32S3

#include "esp32s3/rom/rom_layout.h"

#if CONFIG_ESP32S3_DATA_CACHE_16KB
#define S3_DCACHE_KB 16
#elif CONFIG_ESP32S3_DATA_CACHE_32KB
#define S3_DCACHE_KB 32
#else
#define S3_DCACHE_KB 64
#endif
#ifdef CONFIG_SPIRAM
#define S3_PSRAM 1
#else
#define S3_PSRAM 0
#endif
#ifdef CONFIG_ESP_SYSTEM_MEMPROT
#define S3_MEMPROT 1
#else
#define S3_MEMPROT 0
#endif
#ifdef CONFIG_ESP_CONSOLE_USB_CDC
#define S3_ROM_USB 1
#else
#define S3_ROM_USB 0
#endif
#ifdef CONFIG_BT_ENABLED
#define S3_BLUETOOTH 1
#else
#define S3_BLUETOOTH 0
#endif
#include "heap_esp32s3.h"

extern int _data_start, _heap_start, _rtc_force_fast_end, _rtc_reserved_start, _rtc_reserved_end;
_Static_assert(S3_SRAM == SOC_DIRAM_DRAM_LOW && S3_SRAM_CODE == SOC_DIRAM_IRAM_LOW && S3_SRAM_END == SOC_DIRAM_DRAM_HIGH &&
               S3_BOOT_STACKS == SOC_ROM_STACK_START - SOC_ROM_STACK_SIZE && S3_BANK_END <= SOC_DMA_HIGH &&
               S3_RTC_FAST == SOC_RTC_DRAM_LOW && S3_RTC_END == SOC_RTC_DRAM_HIGH, "the ESP32-S3's memory map changed");
#if CONFIG_ESP32S3_TRACEMEM_RESERVE_DRAM > 0
#error "heap_esp32s3.h gives the trace memory to the heap"
#endif
#define AS_DATA(code) ((uintptr_t)(code) - (S3_SRAM_CODE - S3_SRAM))
#define IMAGE_HOLES { (uintptr_t)&_data_start, (uintptr_t)&_heap_start },                 \
                    { AS_DATA(&_iram_start), AS_DATA(&_iram_end) },                       \
                    { S3_RTC_FAST, (uintptr_t)&_rtc_force_fast_end },                     \
                    { (uintptr_t)&_rtc_reserved_start, (uintptr_t)&_rtc_reserved_end }
#define ROM_HOLES   1

/* The table is that of the only ROM there is. Another one says so itself, and then keeps all it reserves. */
static unsigned rom_holes(dheap_hole_t *out)
{
    const ets_rom_layout_t *rom = ets_rom_layout_p;
    if ((uintptr_t)rom->dram0_rtos_reserved_start == S3_ROM_USB_DATA &&
        (uintptr_t)rom->dram_end_usb_dwcotg_rom == S3_ROM_DATA &&
        (uintptr_t)rom->data_start_interface_btdm == S3_ROM_BT_DATA &&
        (uintptr_t)rom->bss_end_interface_btdm == S3_ROM_BT_END) {
        return 0;
    }
    *out = (dheap_hole_t){ (uintptr_t)rom->dram0_rtos_reserved_start, S3_SRAM_END };
    return 1;
}

#elif CONFIG_IDF_TARGET_ESP32P4

#include "esp32p4/rom/rom_layout.h"

#define P4_L2_CACHE CONFIG_CACHE_L2_CACHE_SIZE
#if CONFIG_ESP32P4_SELECTS_REV_LESS_V3
#define P4_REV3 0
#else
#define P4_REV3 1
#endif
#ifdef CONFIG_ESP_SYSTEM_MEMPROT
#define P4_MEMPROT 1
#else
#define P4_MEMPROT 0
#endif
#include "heap_esp32p4.h"
static const dheap_hole_t HEAP_ROM_HOLES[] = { { 0, 0 } };      /* rom_holes() asks the ROM */

extern int _spm_text_start, _spm_data_end, _rtc_reserved_start, _rtc_reserved_end, _rtc_force_slow_end;
_Static_assert(P4_SRAM == SOC_DRAM_LOW && P4_SRAM_END == SOC_DRAM_HIGH && P4_LP_RAM == SOC_RTC_DRAM_LOW &&
               P4_LP_END == SOC_RTC_DRAM_HIGH && P4_SPM == SOC_SPM_LOW && P4_SPM_END == SOC_SPM_HIGH,
               "the ESP32-P4's memory map changed");
#if CONFIG_ULP_COPROC_ENABLED || CONFIG_ULP_COPROC_RUN_FROM_HP_MEM || CONFIG_P4_REV3_MSPI_CRASH_AFTER_POWER_UP_WORKAROUND
#error "heap_esp32p4.h gives the memory of the low-power core to the heap"
#endif
#if P4_REV3
_Static_assert(P4_BOOT_STACKS == SOC_ROM_STACK_START_REV2 - SOC_ROM_STACK_SIZE, "the ROM's stacks moved");
extern int _data_start, _heap_start;
#define DATA_HOLES  { (uintptr_t)&_data_start, (uintptr_t)&_heap_start }
#else
_Static_assert(P4_BOOT_STACKS == SOC_ROM_STACK_START - SOC_ROM_STACK_SIZE && P4_ROM_END == SOC_DIRAM_ROM_RESERVE_HIGH,
               "the ROM's stacks moved");
extern int _data_start_low, _heap_start_low, _data_start_high, _heap_start_high;
#define DATA_HOLES  { (uintptr_t)&_data_start_low, (uintptr_t)&_heap_start_low },         \
                    { (uintptr_t)&_data_start_high, (uintptr_t)&_heap_start_high }
#endif
#define IMAGE_HOLES DATA_HOLES, { (uintptr_t)&_iram_start, (uintptr_t)&_iram_end },       \
                    { (uintptr_t)&_spm_text_start, (uintptr_t)&_spm_data_end },           \
                    { (uintptr_t)&_rtc_reserved_start, (uintptr_t)&_rtc_reserved_end },   \
                    { (uintptr_t)&_rtc_reserved_end, (uintptr_t)&_rtc_force_slow_end }
#define ROM_HOLES   1

/* The ROM's variables; those of its USB driver come first and have no user without its USB console. */
static unsigned rom_holes(dheap_hole_t *out)
{
    const ets_rom_layout_t *rom = ets_rom_layout_p;
    uintptr_t from = (uintptr_t)rom->dram0_rtos_reserved_start;
#ifndef CONFIG_ESP_CONSOLE_USB_CDC
    if ((uintptr_t)rom->dram_start_usb_dwcotg_rom == from) from = (uintptr_t)rom->dram_end_usb_dwcotg_rom;
#endif
    *out = (dheap_hole_t){ from, P4_ROM_END };
    return 1;
}

#elif CONFIG_IDF_TARGET_ESP32C3

#include "esp32c3/rom/rom_layout.h"

#ifdef CONFIG_ESP_SYSTEM_MEMPROT
#define C3_MEMPROT 1
#else
#define C3_MEMPROT 0
#endif
#include "heap_esp32c3.h"
static const dheap_hole_t HEAP_ROM_HOLES[] = { { 0, 0 } };      /* rom_holes() asks the ROM */

extern int _data_start, _heap_start, _rtc_force_slow_end, _rtc_reserved_start, _rtc_reserved_end;
_Static_assert(C3_SRAM == SOC_DIRAM_DRAM_LOW && C3_SRAM_CODE == SOC_DIRAM_IRAM_LOW && C3_SRAM_END == SOC_DIRAM_DRAM_HIGH &&
               C3_BOOT_STACK == SOC_ROM_STACK_START - SOC_ROM_STACK_SIZE && C3_RTC == SOC_RTC_DRAM_LOW &&
               C3_RTC_END == SOC_RTC_DRAM_HIGH, "the ESP32-C3's memory map changed");
#define AS_DATA(code) ((uintptr_t)(code) - (C3_SRAM_CODE - C3_SRAM))
#define IMAGE_HOLES { (uintptr_t)&_data_start, (uintptr_t)&_heap_start },                 \
                    { AS_DATA(&_iram_start), AS_DATA(&_iram_end) },                       \
                    { C3_RTC, (uintptr_t)&_rtc_force_slow_end },                          \
                    { (uintptr_t)&_rtc_reserved_start, (uintptr_t)&_rtc_reserved_end }
#define ROM_HOLES   1
static unsigned rom_holes(dheap_hole_t *out)
{
    *out = (dheap_hole_t){ (uintptr_t)ets_rom_layout_p->dram0_rtos_reserved_start, C3_SRAM_END };
    return 1;
}

#else
#error "no heap table for this chip: write arch/<arch>/hal/heap_<chip>.h (docs/dev/adding-an-architecture.md)"
#endif

/* SOC_RESERVE_MEMORY_REGION(), gathered by the linker script (hal_exec_ram.c, ESP-IDF's Bluetooth controller). */
extern const soc_reserved_region_t soc_reserved_memory_region_start[], soc_reserved_memory_region_end[];
#define OTHER_HOLES_MAX 8u

void heap_caps_init(void)
{
    const dheap_hole_t image[] = { IMAGE_HOLES };
    dheap_hole_t holes[sizeof(image) / sizeof(image[0]) + sizeof(HEAP_ROM_HOLES) / sizeof(HEAP_ROM_HOLES[0]) + ROM_HOLES +
                       OTHER_HOLES_MAX];
    unsigned n = 0;
    for (unsigned i = 0; i < sizeof(image) / sizeof(image[0]); i++) holes[n++] = image[i];
    for (unsigned i = 0; i < sizeof(HEAP_ROM_HOLES) / sizeof(HEAP_ROM_HOLES[0]); i++) holes[n++] = HEAP_ROM_HOLES[i];
    n += rom_holes(&holes[n]);
    const soc_reserved_region_t *r = soc_reserved_memory_region_start;
    if (soc_reserved_memory_region_end - r > (ptrdiff_t)OTHER_HOLES_MAX) abort();
    for (; r < soc_reserved_memory_region_end; r++) holes[n++] = (dheap_hole_t){ (uintptr_t)r->start, (uintptr_t)r->end };

    dheap_piece_t piece[DHEAP_REGIONS_MAX];
    unsigned pieces = dheap_plan(HEAP_SPANS, sizeof(HEAP_SPANS) / sizeof(HEAP_SPANS[0]), holes, n, piece, DHEAP_REGIONS_MAX);
    if (pieces > DHEAP_REGIONS_MAX) abort();
    while (pieces-- > 0) {
        const dheap_piece_t *p = &piece[pieces];
        ESP_EARLY_LOGI("heap_init", "0x%08x: %u B now, %u B once started", (unsigned)p->start,
                       (unsigned)(p->end - p->start), (unsigned)(p->late_end - p->start));
        if (!dheap_regions_add(p)) abort();
    }
}

ESP_SYSTEM_INIT_FN(init_heap, CORE, BIT(0), 100)
{
    heap_caps_init();
    return ESP_OK;
}
