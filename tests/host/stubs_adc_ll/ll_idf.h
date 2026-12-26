#pragma once
#include <stdbool.h>
#include "hal/adc_types.h"
typedef int esp_err_t;
#define ESP_OK 0
#define ESP_ERR_NOT_SUPPORTED 0x106
static inline const char *esp_err_to_name(esp_err_t e) { (void)e; return "err"; }
typedef struct fake_cali *adc_cali_handle_t;
esp_err_t adc_cali_raw_to_voltage(adc_cali_handle_t c, int raw, int *mv);
void fake_rtc_lock(bool on);
#define LL_RTC_ENTER() fake_rtc_lock(true)
#define LL_RTC_EXIT()  fake_rtc_lock(false)
bool ll_adc_try_lock(adc_unit_t u);
void ll_adc_unlock(adc_unit_t u);
void ll_adc_power(bool on);
void ll_adc_analog_clock(bool on);
void ll_adc_init_code_load(adc_unit_t u, adc_atten_t a);
void ll_adc_init_code_apply(adc_unit_t u, adc_atten_t a);
esp_err_t ll_adc_cali_create(adc_unit_t u, adc_channel_t ch, adc_atten_t a, adc_bitwidth_t b, adc_cali_handle_t *out);
void ll_adc_cali_delete(adc_cali_handle_t c);
