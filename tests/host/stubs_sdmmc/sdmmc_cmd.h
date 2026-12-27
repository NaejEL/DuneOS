#pragma once
#include "driver/sdmmc_host.h"
esp_err_t sdmmc_card_init(const sdmmc_host_t *host, sdmmc_card_t *card);
esp_err_t sdmmc_io_read_byte(sdmmc_card_t *c, uint32_t fn, uint32_t reg, uint8_t *out);
esp_err_t sdmmc_io_write_byte(sdmmc_card_t *c, uint32_t fn, uint32_t reg, uint8_t in, uint8_t *out);
esp_err_t sdmmc_io_read_bytes(sdmmc_card_t *c, uint32_t fn, uint32_t addr, void *dst, size_t n);
esp_err_t sdmmc_io_write_bytes(sdmmc_card_t *c, uint32_t fn, uint32_t addr, const void *src, size_t n);
esp_err_t sdmmc_io_read_blocks(sdmmc_card_t *c, uint32_t fn, uint32_t addr, void *dst, size_t n);
esp_err_t sdmmc_io_write_blocks(sdmmc_card_t *c, uint32_t fn, uint32_t addr, const void *src, size_t n);
esp_err_t sdmmc_io_wait_int(sdmmc_card_t *c, uint32_t ticks);
