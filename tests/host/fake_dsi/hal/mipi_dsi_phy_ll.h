#pragma once
#include "hal/mipi_dsi_host_ll.h"
#define MIPI_DSI_LL_MIN_PHY_MBPS 80
#define MIPI_DSI_LL_MAX_PHY_MBPS 1500
extern bool g_pll_locks, g_phy_on;
extern uint8_t g_phy[256][2];
void fake_phy_clock(int level);
extern uint8_t g_phy_bus;
extern bool g_phy_is_addr;
#define mipi_dsi_phy_ll_is_pll_locked(d)         (g_pll_locks)
#define mipi_dsi_phy_ll_are_lanes_stopped(d, n)  ((void)(n), g_pll_locks)
#define mipi_dsi_phy_ll_write_clock(d, level, c) fake_phy_clock(level)
#define mipi_dsi_phy_ll_write_reg_addr(d, a)     (g_phy_bus = (a), g_phy_is_addr = true)
#define mipi_dsi_phy_ll_write_reg_val(d, v)      (g_phy_bus = (v), g_phy_is_addr = false)
#define mipi_dsi_phy_ll_set_data_lane_number(d, n)  ((void)0)
#define mipi_dsi_phy_ll_power_on_off(d, on)      (g_phy_on = (on))
#define mipi_dsi_phy_ll_reset(d)                 ((void)0)
#define mipi_dsi_phy_ll_enable_clock_lane(d, on) ((void)0)
#define mipi_dsi_phy_ll_force_pll(d, on)         ((void)0)
#define mipi_dsi_phy_ll_set_switch_time(...)     ((void)0)
#define mipi_dsi_phy_ll_set_max_read_time(d, n)  ((void)0)
#define mipi_dsi_phy_ll_set_stop_wait_time(d, n) ((void)0)
