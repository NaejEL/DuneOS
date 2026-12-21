/* sdk/led's effect engine, built with only the four effects the bars use (LED_FX_SUBSET in
 * sdk/led/include/duneos/led_fx.h): the other thirteen would cost the app several kilobytes of code. */
#include "duneos/led_fx.h"

#define LED_FX_SUBSET ((1u << LED_FX_SOLID) | (1u << LED_FX_BREATHE) | (1u << LED_FX_LEVEL) | (1u << LED_FX_STATUS))

#include "../../../lib/ledfx/led_fx.c"
