#pragma once
#include <stdbool.h>
#include <stdint.h>
extern unsigned g_const_one_connects;
static inline void esp_rom_gpio_connect_in_signal(uint32_t gpio, uint32_t sig, bool inv)
{
    (void)sig; (void)inv;
    if (gpio == 0x38)
        g_const_one_connects++;
}
