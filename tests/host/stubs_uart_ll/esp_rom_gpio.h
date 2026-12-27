#pragma once
#include <stdbool.h>
#include <stdint.h>
extern unsigned g_const_one_connects;
void esp_rom_gpio_connect_out_signal(uint32_t gpio, uint32_t sig, bool out_inv, bool oen_inv);
static inline void esp_rom_gpio_connect_in_signal(uint32_t gpio, uint32_t sig, bool inv)
{
    (void)sig; (void)inv;
    if (gpio == 0x38)
        g_const_one_connects++;
}
