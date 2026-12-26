#pragma once
#include <stdbool.h>
#include <stdint.h>
typedef int esp_err_t;
typedef int gpio_num_t;
esp_err_t gpio_iomux_input(gpio_num_t gpio_num, int func, uint32_t signal_idx);
esp_err_t gpio_iomux_output(gpio_num_t gpio_num, int func);
esp_err_t gpio_matrix_output(gpio_num_t gpio_num, uint32_t signal_idx, bool out_inv, bool oen_inv);
esp_err_t gpio_matrix_input(gpio_num_t gpio_num, uint32_t signal_idx, bool in_inv);
