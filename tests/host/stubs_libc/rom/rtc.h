#pragma once
#include <stdint.h>
extern uint32_t fake_kept[2];
#define RTC_BOOT_TIME_LOW_REG  0
#define RTC_BOOT_TIME_HIGH_REG 1
#define REG_READ(r)     (fake_kept[r])
#define REG_WRITE(r, v) (fake_kept[r] = (v))
