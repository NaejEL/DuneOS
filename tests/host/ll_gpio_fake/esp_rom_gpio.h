#pragma once
#include <stdbool.h>
#include <stdint.h>
void esp_rom_gpio_connect_out_signal(uint32_t gpio, uint32_t sig, bool out_inv, bool oen_inv);
