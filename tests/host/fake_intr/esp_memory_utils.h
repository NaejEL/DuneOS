#pragma once
#include <stdbool.h>
bool esp_ptr_in_iram(const void *p);
static inline bool esp_ptr_in_rtc_iram_fast(const void *p) { (void)p; return false; }
static inline bool esp_ptr_in_rom(const void *p) { (void)p; return false; }
