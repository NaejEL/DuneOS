#pragma once
#include "hal/gpio_types.h"
typedef struct { struct { uint32_t int_type; } pin[64]; } gpio_dev_t;
extern gpio_dev_t fake_gpio_hw;
typedef struct { struct { uint32_t mcu_sel; uint32_t fun_wpu; } gpio[64]; } io_mux_dev_t;
extern io_mux_dev_t fake_io_mux;
#define IO_MUX fake_io_mux
void gpio_ll_set_input_signal_from(gpio_dev_t *hw, uint32_t signal_idx, bool from_gpio_matrix);
#define GPIO_LL_GET_HW(n) (&fake_gpio_hw)
#define GPIO_LL_INTR_SOURCE0 16
int  gpio_ll_get_level(gpio_dev_t *hw, int g);
void gpio_ll_set_level(gpio_dev_t *hw, int g, uint32_t v);
void gpio_ll_pullup_en(gpio_dev_t *hw, int g);
void gpio_ll_pullup_dis(gpio_dev_t *hw, int g);
void gpio_ll_pulldown_en(gpio_dev_t *hw, int g);
void gpio_ll_pulldown_dis(gpio_dev_t *hw, int g);
void gpio_ll_input_enable(gpio_dev_t *hw, int g);
void gpio_ll_input_disable(gpio_dev_t *hw, int g);
bool gpio_ll_input_is_enabled(gpio_dev_t *hw, int g);
void gpio_ll_od_disable(gpio_dev_t *hw, int g);
void gpio_ll_od_enable(gpio_dev_t *hw, int g);
void gpio_ll_hold_en(gpio_dev_t *hw, int g);
void gpio_ll_hold_dis(gpio_dev_t *hw, int g);
void gpio_ll_set_drive_capability(gpio_dev_t *hw, int g, gpio_drive_cap_t cap);
void gpio_ll_sleep_input_enable(gpio_dev_t *hw, int g);
void gpio_ll_sleep_input_disable(gpio_dev_t *hw, int g);
void gpio_ll_sleep_output_enable(gpio_dev_t *hw, int g);
void gpio_ll_sleep_output_disable(gpio_dev_t *hw, int g);
void gpio_ll_sleep_pullup_en(gpio_dev_t *hw, int g);
void gpio_ll_sleep_pullup_dis(gpio_dev_t *hw, int g);
void gpio_ll_sleep_pulldown_en(gpio_dev_t *hw, int g);
void gpio_ll_sleep_pulldown_dis(gpio_dev_t *hw, int g);
void gpio_ll_output_enable(gpio_dev_t *hw, int g);
void gpio_ll_output_disable(gpio_dev_t *hw, int g);
void gpio_ll_set_input_signal_matrix_source(gpio_dev_t *hw, uint32_t s, uint32_t n, bool i);
void gpio_ll_set_output_signal_matrix_source(gpio_dev_t *hw, int g, uint32_t sig, bool inv);
void gpio_ll_set_output_enable_ctrl(gpio_dev_t *hw, int g, bool by_periph, bool inv);
void gpio_ll_func_sel(gpio_dev_t *hw, int g, int fun);
void gpio_ll_intr_disable(gpio_dev_t *hw, int g);
void gpio_ll_intr_enable_on_core(gpio_dev_t *hw, uint32_t core, int g);
void gpio_ll_set_intr_type(gpio_dev_t *hw, int g, gpio_int_type_t t);
void gpio_ll_clear_intr_status(gpio_dev_t *hw, uint32_t mask);
void gpio_ll_clear_intr_status_high(gpio_dev_t *hw, uint32_t mask);
void gpio_ll_get_intr_status(gpio_dev_t *hw, uint32_t core, uint32_t *status);
void gpio_ll_get_intr_status_high(gpio_dev_t *hw, uint32_t core, uint32_t *status);
void gpio_ll_wakeup_enable(gpio_dev_t *hw, int g);
void gpio_ll_wakeup_disable(gpio_dev_t *hw, int g);
void gpio_ll_sleep_sel_dis(gpio_dev_t *hw, int g);
void gpio_ll_sleep_sel_en(gpio_dev_t *hw, int g);
void gpio_ll_pin_input_hysteresis_disable(gpio_dev_t *hw, int g);
