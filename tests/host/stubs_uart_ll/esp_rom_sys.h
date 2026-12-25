#pragma once
#include <stdint.h>
extern unsigned g_rom_delay_calls;
static inline void esp_rom_delay_us(uint32_t us) { (void)us; g_rom_delay_calls++; }
