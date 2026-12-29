#pragma once

/*
 * The ESP32-S3's part of ll_flash.h, which includes it: SPIMEM1, one cache and one MMU table for both
 * cores, invalidation by address.
 */

#include "esp_cache.h"
#include "ll_idf.h"
#include "hal/cache_ll.h"
#include "hal/mmu_ll.h"
#include "hal/spimem_flash_ll.h"
#include "soc/ext_mem_defs.h"
#include "soc/spi_mem_struct.h"

typedef struct {
    uint32_t user, user1, user2, ctrl, addr_4byte;
} ll_flash_saved_t;

DUNEOS_NOR_FN bool ll_flash_idle(void)
{
    for (uint32_t i = 0; !spimem_flash_ll_host_idle(&SPIMEM1); i++)
        if (i > LL_FLASH_CMD_SPINS) return false;
    return true;
}

DUNEOS_NOR_FN void ll_flash_save(ll_flash_saved_t *s)
{
    s->user = SPIMEM1.user.val;
    s->user1 = SPIMEM1.user1.val;
    s->user2 = SPIMEM1.user2.val;
    s->ctrl = SPIMEM1.ctrl.val;
    s->addr_4byte = SPIMEM1.cache_fctrl.usr_cmd_4byte;
}

DUNEOS_NOR_FN void ll_flash_restore(const ll_flash_saved_t *s)
{
    SPIMEM1.user.val = s->user;
    SPIMEM1.user1.val = s->user1;
    SPIMEM1.user2.val = s->user2;
    SPIMEM1.ctrl.val = s->ctrl;
    SPIMEM1.cache_fctrl.usr_cmd_4byte = s->addr_4byte;
}

/* The registers of each command are, bit for bit, those ESP-IDF 6.1.1's driver sets for the same one. */
static bool LL_FLASH_IRAM nor_bus_run(void *bus, const duneos_nor_cmd_t *c)
{
    (void)bus;
    spi_mem_dev_t *hw = &SPIMEM1;
    if (!ll_flash_idle()) return false;

    uint32_t addr = c->addr, addr_bits = c->addr_bytes * 8u, out = c->tx ? c->n : 0, in = c->rx ? c->n : 0;
    uint32_t low = addr & 0xFFu;
    const void *tx = c->tx;
    /* The S3 checks an erase against its memory permissions only when the command has a data phase:
     * the last byte of the address goes there. */
    if (addr_bits && !out && !in) {
        addr >>= 8;
        addr_bits -= 8;
        tx = &low;
        out = 1;
    }
    hw->user.val = 0;
    spimem_flash_ll_set_cs_pin(hw, 0);
    spimem_flash_ll_set_hold(hw, 1);
    spimem_flash_ll_set_cs_setup(hw, 1);
    hw->ctrl.val = 0;
    spimem_flash_ll_set_dummy_out(hw, 0, 1);       /* the data lines rest high */
    spimem_flash_ll_set_read_mode(hw, SPI_FLASH_FASTRD);
    spimem_flash_ll_set_command(hw, c->op, 8);
    spimem_flash_ll_set_addr_bitlen(hw, addr_bits);
    if (addr_bits)
        spimem_flash_ll_set_usr_address(hw, addr, addr_bits);
    spimem_flash_ll_set_dummy(hw, c->dummy);
    spimem_flash_ll_set_mosi_bitlen(hw, out * 8u);
    if (out) spimem_flash_ll_set_buffer_data(hw, tx, out);
    spimem_flash_ll_set_miso_bitlen(hw, in * 8u);
    spimem_flash_ll_user_start(hw, false);
    if (!ll_flash_idle()) return false;
    if (in) spimem_flash_ll_get_buffer_data(hw, c->rx, in);
    return true;
}

static inline void ll_flash_set_clock(void)
{
    uint32_t src = spimem_flash_ll_get_source_freq_mhz();
    SPIMEM1.clock.val = spimem_flash_ll_calculate_clock_reg((uint8_t)((src + LL_FLASH_MHZ - 1u) / LL_FLASH_MHZ));
}

/* The window's lines over a range just written. */
static inline void ll_flash_forget(const uint8_t *p, uint32_t n)
{
    const uintptr_t line = CONFIG_ESP32S3_DATA_CACHE_LINE_SIZE;
    uintptr_t from = (uintptr_t)p & ~(line - 1), to = ((uintptr_t)p + n + line - 1) & ~(line - 1);
    (void)esp_cache_msync((void *)from, to - from, ESP_CACHE_MSYNC_FLAG_DIR_M2C);
}
