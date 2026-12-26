#pragma once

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
