/*
 * duneos/hal_flash.h — DuneOS Hardware Interface: a named flash partition
 *
 * Pure-C public API.  No ESP-IDF types.
 * Implementation: arch/xtensa_esp32s3/hal/hal_flash.c (esp_partition)
 *
 * The block device under the native LittleFS (ADR 062, S4). Offsets are
 * relative to the partition. Every call returns 0 or -errno (ADR 001).
 */
#pragma once

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct duneos_hal_flash duneos_hal_flash_t;

/* -ENOENT when the partition table has no data partition called `label`. The
 * handle is the table entry: it is never freed. */
int duneos_hal_flash_open(const char *label, duneos_hal_flash_t **out);

size_t duneos_hal_flash_size(const duneos_hal_flash_t *flash);

int duneos_hal_flash_read(const duneos_hal_flash_t *flash, uint32_t off, void *buf, size_t n);

/* The range must have been erased. */
int duneos_hal_flash_write(const duneos_hal_flash_t *flash, uint32_t off, const void *buf, size_t n);

/* `off` and `n` are multiples of the 4096-byte erase sector. */
int duneos_hal_flash_erase(const duneos_hal_flash_t *flash, uint32_t off, size_t n);

#ifdef __cplusplus
}
#endif
