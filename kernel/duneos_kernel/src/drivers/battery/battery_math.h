#pragma once

#include <stdint.h>

/* Pin millivolts times the board's divider factor, clamped to uint16_t. */
uint16_t battery_cell_mv(uint32_t pin_mv, uint32_t vdiv_factor);

/* Linear percent between empty and full; 0 when full <= empty. */
uint8_t battery_percent(uint32_t cell_mv, uint32_t empty_mv, uint32_t full_mv);
