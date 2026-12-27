/*
 * arch/xtensa_esp32s3/hal/hal_efuse.c — ESP-IDF's eFuse calls (esp_efuse.h), the ones that read
 *
 * For ESP-IDF's code still in the image: the MAC address, the ADC calibration, the start-up checks. There is no
 * function that writes an eFuse: a caller of one is a link error. The RISC-V
 * images build this file too: the block layout is the only difference between the chips.
 */
#include <assert.h>
#include <string.h>

#include "esp_attr.h"
#include "esp_efuse.h"
#include "esp_efuse_table.h"
#include "hal/efuse_hal.h"
#include "sdkconfig.h"
#include "soc/efuse_reg.h"

#define WORD_BITS 32u

/* The read registers of a block, or NULL for a word past its end. */
static const volatile uint32_t *read_reg(esp_efuse_block_t block, unsigned word)
{
    static const struct { uint32_t base; uint8_t words; } k_blocks[] = {
#if CONFIG_IDF_TARGET_ESP32
        { EFUSE_BLK0_RDATA0_REG, 7 },
        { EFUSE_BLK1_RDATA0_REG, 8 },
        { EFUSE_BLK2_RDATA0_REG, 8 },
        { EFUSE_BLK3_RDATA0_REG, 8 },
#else
        { EFUSE_RD_WR_DIS_REG, 6 },
#if CONFIG_IDF_TARGET_ESP32P4
        { EFUSE_RD_MAC_SYS_0_REG, 6 },
#else
        { EFUSE_RD_MAC_SPI_SYS_0_REG, 6 },
#endif
        { EFUSE_RD_SYS_PART1_DATA0_REG, 8 },
        { EFUSE_RD_USR_DATA0_REG, 8 },
        { EFUSE_RD_KEY0_DATA0_REG, 8 },
        { EFUSE_RD_KEY1_DATA0_REG, 8 },
        { EFUSE_RD_KEY2_DATA0_REG, 8 },
        { EFUSE_RD_KEY3_DATA0_REG, 8 },
        { EFUSE_RD_KEY4_DATA0_REG, 8 },
        { EFUSE_RD_KEY5_DATA0_REG, 8 },
        { EFUSE_RD_SYS_PART2_DATA0_REG, 8 },
#endif
    };
    _Static_assert(sizeof(k_blocks) / sizeof(k_blocks[0]) == EFUSE_BLK_MAX, "a block of this chip is missing");
    if ((unsigned)block >= EFUSE_BLK_MAX || word >= k_blocks[block].words) return NULL;
    return (const volatile uint32_t *)(uintptr_t)k_blocks[block].base + word;
}

int esp_efuse_get_field_size(const esp_efuse_desc_t *field[])
{
    int bits = 0;
    for (; field && *field; field++) bits += (*field)->bit_count;
    return bits;
}

esp_err_t esp_efuse_read_field_blob(const esp_efuse_desc_t *field[], void *dst, size_t dst_size_bits)
{
    if (!field || !dst || dst_size_bits == 0) return ESP_ERR_INVALID_ARG;
    uint8_t *out = dst;
    size_t at = 0;
    memset(out, 0, (dst_size_bits + 7) / 8);
    for (; *field; field++) {
        for (unsigned bit = (*field)->bit_start; bit < (*field)->bit_start + (*field)->bit_count; bit++, at++) {
            if (at == dst_size_bits) return ESP_OK;
            const volatile uint32_t *reg = read_reg((*field)->efuse_block, bit / WORD_BITS);
            if (!reg) return ESP_ERR_CODING;
            if ((*reg >> (bit % WORD_BITS)) & 1) out[at / 8] |= (uint8_t)(1u << (at % 8));
        }
    }
    return ESP_OK;
}

bool esp_efuse_read_field_bit(const esp_efuse_desc_t *field[])
{
    uint8_t value = 0;
    esp_err_t err = esp_efuse_read_field_blob(field, &value, 1);
    assert(err == ESP_OK);
    return err == ESP_OK && value;
}

uint32_t esp_efuse_get_pkg_ver(void)
{
    uint32_t version = 0;
#if CONFIG_IDF_TARGET_ESP32
    (void)esp_efuse_read_field_blob(ESP_EFUSE_CHIP_VER_PKG, &version, 4);  /* bits, in two fields */
#else
    (void)esp_efuse_read_field_blob(ESP_EFUSE_PKG_VERSION, &version, (size_t)esp_efuse_get_field_size(ESP_EFUSE_PKG_VERSION));
#endif
    return version;
}

/* In RAM: the flash driver asks with the cache off. */
bool IRAM_ATTR esp_efuse_is_flash_encryption_enabled(void)
{
    return efuse_hal_flash_encryption_enabled();
}

/* The ESP32-C3 may read BLOCK0 with an error at start-up; ESP-IDF restarts the chip when this fails. */
esp_err_t esp_efuse_check_errors(void)
{
#if CONFIG_IDF_TARGET_ESP32C3
    if (!(REG_READ(EFUSE_RD_REPEAT_DATA3_REG) & EFUSE_ERR_RST_ENABLE)) return ESP_OK;
    for (uint32_t i = 0; i <= (EFUSE_RD_REPEAT_ERR4_REG - EFUSE_RD_REPEAT_ERR0_REG) / sizeof(uint32_t); i++) {
        uint32_t wrong = REG_READ(EFUSE_RD_REPEAT_ERR0_REG + i * sizeof(uint32_t));
        if (wrong & REG_READ(EFUSE_RD_REPEAT_DATA0_REG + i * sizeof(uint32_t))) {
            efuse_hal_read();
            return ESP_FAIL;
        }
    }
#endif
    return ESP_OK;
}
