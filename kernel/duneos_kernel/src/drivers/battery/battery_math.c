#include "battery_math.h"

uint16_t battery_cell_mv(uint32_t pin_mv, uint32_t vdiv_factor)
{
    uint64_t mv = (uint64_t)pin_mv * vdiv_factor;
    return mv > UINT16_MAX ? UINT16_MAX : (uint16_t)mv;
}

uint8_t battery_percent(uint32_t cell_mv, uint32_t empty_mv, uint32_t full_mv)
{
    if (full_mv <= empty_mv || cell_mv <= empty_mv) return 0;
    if (cell_mv >= full_mv) return 100;
    return (uint8_t)((cell_mv - empty_mv) * 100 / (full_mv - empty_mv));
}
