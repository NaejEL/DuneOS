#pragma once
#define SOC_ADC_PERIPH_NUM       2
#define SOC_ADC_RTC_MAX_BITWIDTH 12
#if defined(FAKE_ESP32)
#define SOC_ADC_CHANNEL_NUM(u)   ((u) == 0 ? 8 : 10)
#define SOC_ADC_RTC_MIN_BITWIDTH 9
#else
#define SOC_ADC_CHANNEL_NUM(u)   (10)
#define SOC_ADC_RTC_MIN_BITWIDTH 12
#define SOC_ADC_ARBITER_SUPPORTED      1
#define SOC_ADC_CALIBRATION_V1_SUPPORTED 1
#endif
