#pragma once

#include <stdbool.h>

/*
 * Level wake-up of a pad without a handler, for the HAL files of this directory (hal_encoder.c
 * parks its two lines this way). Both backends of hal_gpio.h define them. The pad's wake-up bit
 * and its wake level are the whole effect: no interrupt is armed, and the caller owns
 * esp_sleep_enable_gpio_wakeup().
 */

int  hal_gpio_wakeup_enable(int gpio_num, int active_level);   /* 0, or -1 with errno */
void hal_gpio_wakeup_disable(int gpio_num);

/* Input buffer, output and pulls off: the pad of an ADC channel. 0 or -EINVAL. */
int  hal_gpio_analog(int gpio_num);

/* What hal_gpio_names.c needs of hal_gpio.c. The pad is valid; `mode` and `intr` are ESP-IDF's gpio_mode_t
 * and gpio_int_type_t. The first two take the lock of the pads, the others are called under it. */
int  hal_gpio_config_pin(int gpio_num, unsigned mode, bool pull_up, bool pull_down, unsigned intr);
void hal_gpio_park(int gpio_num);
void hal_gpio_lock(void);
void hal_gpio_unlock(void);
void hal_gpio_mode(int gpio_num, unsigned mode);
void hal_gpio_output_off(int gpio_num);
void hal_gpio_pullup(int gpio_num, bool on);
void hal_gpio_pulldown(int gpio_num, bool on);
void hal_gpio_intr(int gpio_num, bool on);
