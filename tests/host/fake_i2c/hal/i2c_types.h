#pragma once

#include <stdint.h>

typedef enum { I2C_BUS_MODE_MASTER = 0, I2C_BUS_MODE_SLAVE } i2c_bus_mode_t;
typedef enum { I2C_DATA_MODE_MSB_FIRST = 0, I2C_DATA_MODE_LSB_FIRST } i2c_trans_mode_t;

typedef struct {
    uint16_t clkm_div, scl_low, scl_high, scl_wait_high, sda_hold, sda_sample, setup, hold, tout;
} i2c_hal_clk_config_t;
