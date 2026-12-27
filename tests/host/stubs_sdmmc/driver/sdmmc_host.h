#pragma once
/* The slice of ESP-IDF's SDMMC host driver that hosted_sdio.c names. */
#include <stddef.h>
#include <stdint.h>
typedef int esp_err_t;
#define ESP_OK                0
#define ESP_FAIL              (-1)
#define ESP_ERR_INVALID_STATE 0x103
#define ESP_ERR_TIMEOUT       0x107
typedef struct { int width, clk, cmd, d0, d1, d2, d3; } sdmmc_slot_config_t;
#define SDMMC_SLOT_CONFIG_DEFAULT() { .width = 0 }
typedef struct { int slot, max_freq_khz, command_timeout_ms; void *dma_aligned_buffer; } sdmmc_host_t;
#define SDMMC_HOST_DEFAULT() { .slot = 1, .max_freq_khz = 20000 }
typedef struct { sdmmc_host_t host; int real_freq_khz, log_bus_width; } sdmmc_card_t;
esp_err_t sdmmc_host_init(void);
esp_err_t sdmmc_host_init_slot(int slot, const sdmmc_slot_config_t *cfg);
esp_err_t sdmmc_host_deinit_slot(int slot);
