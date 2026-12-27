#pragma once
#include <stdint.h>
void rtc_isr_noniram_disable(uint32_t core);
void rtc_isr_noniram_enable(uint32_t core);
#define RTC_INTR_FLAG_IRAM 1
