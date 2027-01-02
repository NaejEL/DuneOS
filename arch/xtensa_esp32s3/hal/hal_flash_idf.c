/*
 * arch/xtensa_esp32s3/hal/hal_flash_idf.c — ESP-IDF implementation of duneos/hal_flash.h
 */
#include "duneos/hal_flash.h"

#include <errno.h>

#include "esp_partition.h"

static const esp_partition_t *part(const duneos_hal_flash_t *flash)
{
    return (const esp_partition_t *)flash;
}

int duneos_hal_flash_open(const char *label, duneos_hal_flash_t **out)
{
    const esp_partition_t *p = esp_partition_find_first(ESP_PARTITION_TYPE_DATA,
                                                        ESP_PARTITION_SUBTYPE_ANY, label);
    if (!p) return -ENOENT;
    *out = (duneos_hal_flash_t *)p;
    return 0;
}

size_t duneos_hal_flash_size(const duneos_hal_flash_t *flash)
{
    return part(flash)->size;
}

int duneos_hal_flash_read(const duneos_hal_flash_t *flash, uint32_t off, void *buf, size_t n)
{
    return esp_partition_read(part(flash), off, buf, n) == ESP_OK ? 0 : -EIO;
}

int duneos_hal_flash_write(const duneos_hal_flash_t *flash, uint32_t off, const void *buf, size_t n)
{
    return esp_partition_write(part(flash), off, buf, n) == ESP_OK ? 0 : -EIO;
}

int duneos_hal_flash_erase(const duneos_hal_flash_t *flash, uint32_t off, size_t n)
{
    return esp_partition_erase_range(part(flash), off, n) == ESP_OK ? 0 : -EIO;
}

#if CONFIG_DUNEOS_DIAG_OSAL_CONFORMANCE
#include "duneos/diag_flash.h"
#include "esp_flash.h"

int duneos_diag_flash_id(void)
{
    uint32_t id;
    return esp_flash_read_id(NULL, &id) == ESP_OK ? 0 : -EIO;
}
#endif
