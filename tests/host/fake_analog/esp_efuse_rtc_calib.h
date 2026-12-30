#pragma once
#include <stdint.h>
#define ESP_EFUSE_ADC_CALIB_VER_MIN 1
#define ESP_EFUSE_ADC_CALIB_VER_MAX 1
int      esp_efuse_rtc_calib_get_ver(void);
uint32_t esp_efuse_rtc_calib_get_init_code(int version, uint32_t unit, int atten);
int      esp_efuse_rtc_calib_get_chan_compens(int version, uint32_t unit, uint32_t channel, int atten);
