#pragma once
/* One flag per gate and what moved it last, for test_hal_ll_gates.c. */
#include "soc/periph_defs.h"
extern int g_open[PERIPH_MODULE_MAX], g_moves[PERIPH_MODULE_MAX], g_resets, g_calibration, g_locked;
static inline void fake_gate(shared_periph_module_t m, int on) { if (!g_locked) g_moves[m] += 1000; g_open[m] = on; g_moves[m]++; }
static inline void periph_ll_enable_clk_clear_rst(shared_periph_module_t m) { fake_gate(m, 1); }
static inline void periph_ll_disable_clk_set_rst(shared_periph_module_t m) { fake_gate(m, 0); }
static inline void periph_ll_wifi_bt_module_enable_clk(void) { fake_gate(PERIPH_WIFI_BT_COMMON_MODULE, 1); }
static inline void periph_ll_wifi_bt_module_disable_clk(void) { fake_gate(PERIPH_WIFI_BT_COMMON_MODULE, 0); }
static inline void periph_ll_wifi_module_enable_clk_clear_rst(void) { fake_gate(PERIPH_WIFI_MODULE, 1); }
static inline void periph_ll_wifi_module_disable_clk_set_rst(void) { fake_gate(PERIPH_WIFI_MODULE, 0); }
static inline void periph_ll_phy_calibration_module_enable_clk_clear_rst(void) { g_calibration++; }
static inline void periph_ll_reset(shared_periph_module_t m) { (void)m; g_resets += g_locked; }
static inline unsigned periph_ll_get_clk_en_reg(shared_periph_module_t m) { return (unsigned)m; }
