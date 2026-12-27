#pragma once
#include <stdint.h>
void esp_rom_route_intr_matrix(int core, uint32_t source, uint32_t line);
