/* The boot core's board with a pin held low (the M5Stack Core's speaker amplifier input),
 * on top of the peripheral power rail of stubs_boot. */
#ifndef HOST_STUB_BOOT_HOLD_BOARD_CONFIG_H
#define HOST_STUB_BOOT_HOLD_BOARD_CONFIG_H

#define DUNEOS_BOARD_PWR_EN_PIN 10
#define DUNEOS_BOARD_HOLD_LOW_PINS { 25 }

#endif
