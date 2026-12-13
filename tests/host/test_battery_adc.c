/*
 * MAGIC-05: pin millivolts to cell millivolts and percent, from the SHIPPED
 * battery_math.c that drv_battery_adc_simple.c calls.
 */

#include "battery_math.h"
#include "tassert.h"

#define VDIV  2
#define EMPTY 3300
#define FULL  4200

static void case_pin_to_cell_and_percent(void)
{
    static const struct { uint32_t pin; int mv; int pct; } c[] = {
        { 2100, 4200, 100 },
        { 1650, 3300, 0 },
        { 1875, 3750, 50 },
        { 1000, 2000, 0 },
        { 2500, 5000, 100 },
    };
    for (unsigned i = 0; i < sizeof(c) / sizeof(c[0]); i++) {
        uint16_t mv = battery_cell_mv(c[i].pin, VDIV);
        CHECK_INT(mv, c[i].mv);
        CHECK_INT(battery_percent(mv, EMPTY, FULL), c[i].pct);
    }
}

static void case_clamp(void)
{
    CHECK_INT(battery_cell_mv(40000, 2), 65535);
    CHECK_INT(battery_cell_mv(0xFFFFFFFFu, 0xFFFFFFFFu), 65535);
    CHECK_INT(battery_cell_mv(0, 2), 0);
}

static void case_degenerate_range(void)
{
    CHECK_INT(battery_percent(4000, 4200, 3300), 0);
    CHECK_INT(battery_percent(4000, 3300, 3300), 0);
    CHECK_INT(battery_percent(65535, 3300, 3300), 0);
}

int main(void)
{
    case_pin_to_cell_and_percent();
    case_clamp();
    case_degenerate_range();
    return t_report("test_battery_adc");
}
