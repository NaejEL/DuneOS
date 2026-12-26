#pragma once
/* The names of hal/adc_ll.h (ESP-IDF 6.1.1) hal_adc.c uses; the model behind them is in test_hal_ll_adc.c. */
#include <stdbool.h>
#include <stdint.h>
#include "sdkconfig.h"
#include "hal/adc_types.h"
#include "soc/soc_caps.h"

typedef enum { ADC_LL_CTRL_RTC, ADC_LL_CTRL_ULP, ADC_LL_CTRL_DIG, ADC_LL_CTRL_ARB } adc_ll_controller_t;

#define ADC_LL_EVENT_ADC1_ONESHOT_DONE 1u
#define ADC_LL_EVENT_ADC2_ONESHOT_DONE 2u
#define ADC_LL_SAR_CLK_DIV_DEFAULT(u)  1
#define ADC_LL_PWDET_CCT_DEFAULT       4
#if defined(FAKE_ESP32)
#define ADC_LL_DATA_INVERT_DEFAULT(u)  1
#else
#define ADC_LL_DATA_INVERT_DEFAULT(u)  0
typedef enum { ADC_ARB_MODE_SHIELD, ADC_ARB_MODE_FIX, ADC_ARB_MODE_LOOP } adc_arbiter_mode_t;
typedef struct { adc_arbiter_mode_t mode; uint8_t rtc_pri, dig_pri, pwdet_pri; } adc_arbiter_t;
#define ADC_ARBITER_CONFIG_DEFAULT() { .mode = ADC_ARB_MODE_FIX, .rtc_pri = 1, .dig_pri = 0, .pwdet_pri = 2 }
void adc_ll_set_arbiter_work_mode(adc_arbiter_mode_t mode);
void adc_ll_set_arbiter_priority(uint8_t rtc, uint8_t dig, uint8_t pwdet);
#endif

typedef struct { struct { uint32_t meas_status; } sar_slave_addr1; } sens_dev_t;
extern sens_dev_t SENS;
#define HAL_FORCE_READ_U32_REG_FIELD(reg, field) ((reg).field)

void adc_ll_hall_disable(void);
void adc_ll_amp_disable(void);
void adc_ll_set_sar_clk_div(adc_unit_t u, uint32_t div);
void adc_ll_pwdet_set_cct(uint32_t cct);
void adc_ll_set_controller(adc_unit_t u, adc_ll_controller_t c);
void adc_ll_calibration_init(adc_unit_t u);
void adc_oneshot_ll_output_invert(adc_unit_t u, bool inv);
void adc_oneshot_ll_set_atten(adc_unit_t u, adc_channel_t ch, adc_atten_t a);
void adc_oneshot_ll_set_output_bits(adc_unit_t u, adc_bitwidth_t b);
void adc_oneshot_ll_set_channel(adc_unit_t u, adc_channel_t ch);
void adc_oneshot_ll_start(adc_unit_t u, bool en);
bool adc_oneshot_ll_get_event(uint32_t event);
uint32_t adc_oneshot_ll_get_raw_result(adc_unit_t u);
bool adc_oneshot_ll_raw_check_valid(adc_unit_t u, uint32_t raw);
