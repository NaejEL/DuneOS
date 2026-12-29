#pragma once

/*
 * The flash of the ESP32-S3 and of the ESP32 under hal_flash.c: commands on SPI1 (the caches read the
 * same chip through SPI0), the stop of everything that reads it, the window it is read through. What
 * the bootloader set, clock, quad mode and pins, is left as it is.
 *
 * tests/host/fake_flash/fake_chip.h stands for this file in the host tests.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "duneos/osal.h"
#include "sdkconfig.h"
#include "esp_attr.h"
#include "esp_flash.h"
#include "esp_memory_utils.h"
#include "esp_private/cache_utils.h"
#include "esp_rom_md5.h"
#include "esp_rom_sys.h"

/* A function that runs while the flash is stopped. `flatten` brings the vendor's inline functions
 * into it: one left outside would be in flash. */
#define LL_FLASH_IRAM     IRAM_ATTR __attribute__((noinline, flatten))
#define DUNEOS_NOR_SHARED static IRAM_ATTR __attribute__((noinline))
#define NOR_BUS_MAX       64u          /* SPI1's buffer */
#include "duneos/nor_chip.h"

#define LL_FLASH_TABLE_AT   CONFIG_PARTITION_TABLE_OFFSET
#define LL_FLASH_CMD_SPINS  1000000u

/* The lock, too: ESP-IDF's own flash functions go through these two, so there is one writer. */
#define ll_flash_stop()  spi_flash_disable_interrupts_caches_and_other_cpu()
#define ll_flash_start() spi_flash_enable_interrupts_caches_and_other_cpu()

/* The clock of the commands, as ESP-IDF's driver computes it. Above 80 MHz it takes it from the tuning
 * of the caches instead, which no board of ours needs. */
#if CONFIG_ESPTOOLPY_FLASHFREQ_80M
#define LL_FLASH_MHZ 80u
#elif CONFIG_ESPTOOLPY_FLASHFREQ_40M
#define LL_FLASH_MHZ 40u
#else
#error "hal_flash.c: a flash clock it does not know"
#endif

#if CONFIG_IDF_TARGET_ESP32
#include "../../xtensa_esp32/hal/ll_flash_esp32.h"
#else
#include "ll_flash_s3.h"
#endif

static inline __attribute__((always_inline)) void nor_bus_wait_us(void *bus, uint32_t us)
{
    (void)bus;
    esp_rom_delay_us(us);
}

/* The chip does not come back: the code in it cannot be fetched, so there is nobody to return to. */
DUNEOS_NOR_FN void __attribute__((noreturn)) ll_flash_lost(void)
{
    esp_rom_software_reset_system();
    for (;;) {
    }
}

/* Can be read while the flash is stopped. */
static inline bool ll_flash_ram(const void *p, size_t n)
{
    return esp_ptr_internal(p) && esp_ptr_internal((const uint8_t *)p + n - 1);
}

static inline void ll_flash_md5(const void *p, size_t n, uint8_t out[16])
{
    md5_context_t c;
    esp_rom_md5_init(&c);
    esp_rom_md5_update(&c, p, n);
    esp_rom_md5_final(out, &c);
}

#if CONFIG_DUNEOS_TARGET_QEMU || defined(FLASH_READ_ONLY) || defined(LL_FLASH_PART)
#if CONFIG_DUNEOS_TARGET_QEMU
#define LL_FLASH_READ_OP    0x03      /* its GigaDevice chip lacks the dummy clocks of 0B */
#define LL_FLASH_READ_DUMMY 0
#else
#define LL_FLASH_READ_OP    0x0B
#define LL_FLASH_READ_DUMMY 8
#endif

/* `out` in internal RAM. */
static int LL_FLASH_IRAM ll_flash_command_read(uint32_t at, uint8_t *out, uint32_t n)
{
    ll_flash_saved_t saved;
    ll_flash_stop();
    ll_flash_save(&saved);
#ifdef LL_FLASH_PART
    const bool ok = ll_flash_read_run(at, out, n);
#else
    bool ok = true;
    for (uint32_t c; ok && n; at += c, out += c, n -= c) {
        c = n < NOR_BUS_MAX ? n : NOR_BUS_MAX;
        const duneos_nor_cmd_t cmd = { .op = LL_FLASH_READ_OP, .addr_bytes = 3, .addr = at, .rx = out, .n = c,
                                       .dummy = LL_FLASH_READ_DUMMY };
        ok = nor_bus_run(NULL, &cmd);
    }
#endif
    ll_flash_restore(&saved);
    ll_flash_start();
    return ok ? 0 : -EIO;
}
#endif

#if CONFIG_DUNEOS_TARGET_QEMU
/* The emulator's caches copy a page of the flash when it is mapped and never look at it again, so a
 * window would show nothing of what is written later. There the flash is read with commands. */
#define LL_FLASH_NO_WINDOW 1

/* A copy, for the partition table. */
static inline int ll_flash_map(uint32_t at, uint32_t n, const uint8_t **out)
{
    uint8_t *p = osal_mem_alloc(n, OSAL_MEM_INTERNAL);
    if (!p) return -ENOMEM;
    *out = p;
    return ll_flash_command_read(at, p, n);
}
#elif !defined(LL_FLASH_PART)
/* What the caches translate addresses with: 64 KiB an entry, one table for the code and the data, the
 * flash and the PSRAM. ESP-IDF fills it at the start-up, from its low end; what is mapped here is
 * taken from the high end. */
#define LL_FLASH_MMU_PAGE 0x10000u

static void LL_FLASH_IRAM ll_flash_map_entries(uint32_t entry, uint32_t at, uint32_t count)
{
    ll_flash_stop();
    for (uint32_t i = 0; i < count; i++)
        mmu_ll_write_entry(0, entry + i, mmu_ll_format_paddr(0, at + i * LL_FLASH_MMU_PAGE, MMU_TARGET_FLASH0),
                           MMU_TARGET_FLASH0);
    cache_bus_mask_t bus = cache_ll_l1_get_bus(0, SOC_DRAM0_CACHE_ADDRESS_LOW + entry * LL_FLASH_MMU_PAGE,
                                               count * LL_FLASH_MMU_PAGE);
    cache_ll_l1_enable_bus(0, bus);
    cache_ll_l1_enable_bus(1, bus);
    ll_flash_start();
}

/* A range of the flash in the address space, for good: 0 or -ENOSPC. */
static inline int ll_flash_map(uint32_t at, uint32_t n, const uint8_t **out)
{
    uint32_t head = at % LL_FLASH_MMU_PAGE, count = (head + n + LL_FLASH_MMU_PAGE - 1) / LL_FLASH_MMU_PAGE;
    uint32_t entry = SOC_MMU_ENTRY_NUM;
    for (uint32_t run = 0; run < count; ) {
        if (entry == 0) return -ENOSPC;
        run = mmu_ll_check_entry_valid(0, --entry) ? 0 : run + 1;
    }
    const uint8_t *p = (const uint8_t *)(uintptr_t)(SOC_DRAM0_CACHE_ADDRESS_LOW + entry * LL_FLASH_MMU_PAGE);
    ll_flash_map_entries(entry, at - head, count);
    ll_flash_forget(p, count * LL_FLASH_MMU_PAGE);
    *out = p + head;
    return 0;
}
#endif
