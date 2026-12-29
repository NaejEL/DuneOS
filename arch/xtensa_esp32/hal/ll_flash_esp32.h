#pragma once

/*
 * The ESP32's part of ll_flash.h, which includes it. One cache and one MMU table per core, behind
 * DPORT, and no way to make a cache forget a range: it forgets everything or nothing. The data window
 * is 4 MiB for the whole image, less than the flash of our boards, so only part of a partition may be
 * in it; the rest is read by commands.
 */
#define LL_FLASH_PART 1

#include "esp32/rom/cache.h"
#include "esp_private/esp_cache_esp32_private.h"
#include "../../xtensa_esp32s3/hal/ll_idf.h"
#include "hal/cache_ll.h"
#include "hal/mmu_ll.h"
#include "hal/spi_flash_ll.h"
#include "soc/ext_mem_defs.h"
#include "soc/spi_struct.h"

/* Clocks an answer is late by, through the GPIO matrix. */
#define LL_FLASH_LATE (LL_FLASH_MHZ == 80u ? 2u : 1u)

typedef struct {
    uint32_t user, user1, user2, ctrl;
} ll_flash_saved_t;

DUNEOS_NOR_FN bool ll_flash_idle(void)
{
    for (uint32_t i = 0; !spi_flash_ll_cmd_is_done(&SPI1); i++)
        if (i > LL_FLASH_CMD_SPINS) return false;
    return true;
}

DUNEOS_NOR_FN void ll_flash_save(ll_flash_saved_t *s)
{
    s->user = SPI1.user.val;
    s->user1 = SPI1.user1.val;
    s->user2 = SPI1.user2.val;
    s->ctrl = SPI1.ctrl.val;
}

DUNEOS_NOR_FN void ll_flash_restore(const ll_flash_saved_t *s)
{
    SPI1.user.val = s->user;
    SPI1.user1.val = s->user1;
    SPI1.user2.val = s->user2;
    SPI1.ctrl.val = s->ctrl;
}

/* The registers of each command are, bit for bit, those of ESP-IDF 6.1.1's spi_flash_hal_common_command,
 * and those of a read, below, the ones of its spi_flash_hal_read. */
static bool LL_FLASH_IRAM nor_bus_run(void *bus, const duneos_nor_cmd_t *c)
{
    (void)bus;
    spi_dev_t *hw = &SPI1;
    if (!ll_flash_idle()) return false;

    const uint32_t addr_bits = c->addr_bytes * 8u, out = c->tx ? c->n : 0, in = c->rx ? c->n : 0;
    spi_flash_ll_reset(hw);
    spi_flash_ll_set_cs_pin(hw, 0);
    spi_flash_ll_set_hold(hw, 0);
    spi_flash_ll_set_cs_setup(hw, 1);
    spi_flash_ll_set_command(hw, c->op, 8);
    spi_flash_ll_set_addr_bitlen(hw, addr_bits);
    spi_flash_ll_set_usr_address(hw, c->addr, addr_bits);
    spi_flash_ll_set_dummy(hw, c->dummy + (in ? LL_FLASH_LATE : 0));
    spi_flash_ll_set_read_mode(hw, SPI_FLASH_FASTRD);
    spi_flash_ll_set_mosi_bitlen(hw, out * 8u);
    if (out) spi_flash_ll_set_buffer_data(hw, c->tx, out);
    spi_flash_ll_set_miso_bitlen(hw, in * 8u);
    spi_flash_ll_user_start(hw, false);
    if (!ll_flash_idle()) return false;
    if (in) spi_flash_ll_get_buffer_data(hw, c->rx, in);
    return true;
}

/* Data lines of a read, 1 until hal_flash.c has seen that the faster read gives the same bytes. */
static uint32_t ll_flash_lines = 1;

/* The lines the caches read with, which is what the bootloader could set up with this chip. */
static inline uint32_t ll_flash_lines_of_the_caches(void)
{
    return SPI0.ctrl.fread_qio ? 4 : SPI0.ctrl.fread_dio ? 2 : 1;
}

/* Set up once, then only the address and the length change. On 2 and 4 lines the address is followed by
 * 4 bits at one, so that the chip still expects a command next time. No `switch` on the lines here: its
 * table would be in flash. */
static bool LL_FLASH_IRAM ll_flash_read_run(uint32_t at, uint8_t *out, uint32_t n)
{
    spi_dev_t *hw = &SPI1;
    if (!ll_flash_idle()) return false;
    const uint32_t lines = ll_flash_lines;
    spi_flash_ll_reset(hw);
    spi_flash_ll_set_cs_pin(hw, 0);
    spi_flash_ll_set_hold(hw, 0);
    spi_flash_ll_set_cs_setup(hw, 1);
    spi_flash_ll_set_command(hw, lines == 4 ? 0xEB : lines == 2 ? 0xBB : 0x0B, 8);
    spi_flash_ll_set_addr_bitlen(hw, lines == 1 ? 24 : 28);
    spi_flash_ll_set_dummy(hw, (lines == 4 ? 5u : lines == 2 ? 2u : 8u) + LL_FLASH_LATE);
    spi_flash_ll_set_mosi_bitlen(hw, 0);
    if (lines == 4)
        spi_flash_ll_set_read_mode(hw, SPI_FLASH_QIO);
    else if (lines == 2)
        spi_flash_ll_set_read_mode(hw, SPI_FLASH_DIO);
    else
        spi_flash_ll_set_read_mode(hw, SPI_FLASH_FASTRD);
    for (uint32_t c, last = 0; n; at += c, out += c, n -= c) {
        c = n < NOR_BUS_MAX ? n : NOR_BUS_MAX;
        spi_flash_ll_set_usr_address(hw, at, 24);
        if (c != last) spi_flash_ll_set_miso_bitlen(hw, c * 8u);
        last = c;
        spi_flash_ll_user_start(hw, false);
        if (!ll_flash_idle()) return false;
        spi_flash_ll_get_buffer_data(hw, out, c);
    }
    return true;
}

static inline void ll_flash_set_clock(void)
{
    const uint32_t src = SPI_FLASH_LL_CLOCK_FREQUENCY_MHZ;
    SPI1.clock.val = spi_flash_ll_calculate_clock_reg(0, (uint8_t)((src + LL_FLASH_MHZ - 1u) / LL_FLASH_MHZ));
}

/* With the flash stopped. External RAM is behind the same caches: what they hold of it is written back
 * first, by ESP-IDF's function, or it would be lost. */
DUNEOS_NOR_FN void ll_flash_flush(void)
{
#if CONFIG_SPIRAM
    cache_sync();
#else
    Cache_Flush(0);
    Cache_Flush(1);
#endif
}

/* Both caches forget everything; `p` and `n` say what for. */
static void LL_FLASH_IRAM ll_flash_forget(const uint8_t *p, uint32_t n)
{
    (void)p;
    (void)n;
    ll_flash_stop();
    ll_flash_flush();
    ll_flash_start();
}

#define LL_FLASH_MMU_PAGE    0x10000u
#define LL_FLASH_MMU_ENTRIES 64u        /* of the data window; the image's constants are at its low end */
#define LL_FLASH_MMU_KEPT    8u         /* left free, for what ESP-IDF maps while it runs */

/* The entries in use, one bit each. */
static uint64_t LL_FLASH_IRAM ll_flash_entries_used(void)
{
    uint64_t used = 0;
    ll_flash_stop();
    for (uint32_t i = 0; i < LL_FLASH_MMU_ENTRIES; i++)
        if (mmu_ll_check_entry_valid(0, i)) used |= 1ull << i;
    ll_flash_start();
    return used;
}

static void LL_FLASH_IRAM ll_flash_map_entries(uint32_t entry, uint32_t at, uint32_t count)
{
    ll_flash_stop();
    for (uint32_t i = 0; i < count; i++)
        for (uint32_t core = 0; core < 2; core++)
            mmu_ll_write_entry(core, entry + i, mmu_ll_format_paddr(core, at + i * LL_FLASH_MMU_PAGE, MMU_TARGET_FLASH0),
                               MMU_TARGET_FLASH0);
    ll_flash_flush();
    cache_ll_l1_enable_bus(0, CACHE_BUS_DBUS0);
    cache_ll_l1_enable_bus(1, CACHE_BUS_DBUS0);
    ll_flash_start();
}

/* As much of the start of a range as there is room for, for good: 0 with `*shown` bytes at `*out`, or
 * -ENOSPC. */
static inline int ll_flash_map_part(uint32_t at, uint32_t n, const uint8_t **out, uint32_t *shown)
{
    const uint32_t head = at % LL_FLASH_MMU_PAGE;
    uint32_t count = (head + n + LL_FLASH_MMU_PAGE - 1) / LL_FLASH_MMU_PAGE, top = LL_FLASH_MMU_ENTRIES, room = 0;
    const uint64_t used = ll_flash_entries_used();
    while (top && (used >> (top - 1) & 1u)) top--;
    while (room < top && !(used >> (top - 1 - room) & 1u)) room++;
    if (room <= LL_FLASH_MMU_KEPT) return -ENOSPC;
    if (count > room - LL_FLASH_MMU_KEPT) count = room - LL_FLASH_MMU_KEPT;
    ll_flash_map_entries(top - count, at - head, count);
    *out = (const uint8_t *)(uintptr_t)(SOC_DROM0_CACHE_ADDRESS_LOW + (top - count) * LL_FLASH_MMU_PAGE + head);
    *shown = count * LL_FLASH_MMU_PAGE - head < n ? count * LL_FLASH_MMU_PAGE - head : n;
    return 0;
}
