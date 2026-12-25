/* The register accessor of the host test of hal_ws2812.c: every access goes through the model of test_ws2812.c. */
#ifndef DUNEOS_WS2812_FAKE_H
#define DUNEOS_WS2812_FAKE_H

#include <stdint.h>

volatile uint32_t *fake_reg(uintptr_t addr);
#define RP2350_REG(addr) (*fake_reg((uintptr_t)(addr)))

#endif
