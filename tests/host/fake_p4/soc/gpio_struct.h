#pragma once
#include <stdint.h>
typedef struct { uint32_t enable_w1ts; } fake_w1ts_t;
typedef struct { uint32_t enable_w1tc; } fake_w1tc_t;
typedef struct { uint32_t out_sel, out_inv_sel, oen_sel, oen_inv_sel; } fake_out_sel_t;
typedef struct { uint32_t in_sel, in_inv_sel, sig_in_sel; } fake_in_sel_t;
typedef struct {
    fake_w1ts_t enable_w1ts;
    fake_w1tc_t enable_w1tc;
    fake_in_sel_t func_in_sel_cfg[256];
    fake_out_sel_t func_out_sel_cfg[56];
} gpio_dev_t;
extern gpio_dev_t GPIO;
