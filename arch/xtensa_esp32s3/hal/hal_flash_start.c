/*
 * hal_flash_start.c — ESP-IDF's flash driver, not started. Its start-up code still calls these five;
 * nothing of the driver runs after it, hal_flash.c has the chip. Answered here, the driver of eight
 * chip kinds, most of it in internal RAM, leaves the image (arch.cmake, --wrap).
 */
#include "esp_flash.h"
#include "esp_flash_chips/spi_flash_chip_driver.h"
#include "esp_private/esp_flash_internal.h"
#include "esp_private/memspi_host_driver.h"
#include "esp_rom_spiflash.h"

esp_err_t __wrap_esp_flash_init_main(esp_flash_t *chip)
{
    chip->size = g_rom_flashchip.chip_size;     /* its caller compares the two */
    return ESP_OK;
}

esp_err_t __wrap_memspi_host_init_pointers(memspi_host_inst_t *host, const memspi_host_config_t *cfg)
{
    (void)host;
    (void)cfg;
    return ESP_OK;
}

void __wrap_spi_flash_chip_list_check(esp_flash_t *chip, uint32_t device_id)
{
    (void)chip;
    (void)device_id;
}

esp_err_t __wrap_esp_flash_app_enable_os_functions(esp_flash_t *chip)
{
    (void)chip;
    return ESP_OK;
}

esp_err_t __wrap_esp_flash_app_init_os_functions(void)
{
#if defined(FLASH_IDF_PARTITIONS) && !CONFIG_IDF_TARGET_ESP32
    /* ESP-IDF's esp_partition maps the table through its own spi_flash_mmap; on the ESP32 its lock is the ROM's. */
    extern esp_err_t flash_mmap_lock_init(void);
    return flash_mmap_lock_init();
#else
    return ESP_OK;
#endif
}
