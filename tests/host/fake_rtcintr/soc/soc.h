#pragma once
#include <stdint.h>
uint32_t REG_READ(int reg);
void     REG_WRITE(int reg, uint32_t value);
#define ETS_RTC_CORE_INTR_SOURCE 39
