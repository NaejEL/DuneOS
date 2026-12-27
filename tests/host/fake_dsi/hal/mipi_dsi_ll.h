#pragma once
#include "ll_idf.h"
#define MIPI_DSI_LL_MAX_DATA_LANES 2
enum { MIPI_DSI_PHY_PLLREF_CLK_SRC_DEFAULT_LEGACY = 1, MIPI_DSI_PHY_CFG_CLK_SRC_DEFAULT, MIPI_DSI_DPI_CLK_SRC_DEFAULT };
enum { MIPI_DSI_LL_FLOW_CONTROLLER_DMA };
#define mipi_dsi_ll_enable_bus_clock(i, on)          fake_gate("dsi", on)
#define mipi_dsi_ll_enable_dpi_clock(i, on)          fake_gate("dpi", on)
#define mipi_dsi_ll_enable_phy_config_clock(i, on)   fake_gate("cfg", on)
#define mipi_dsi_ll_enable_phy_pllref_clock(i, on)   fake_gate("ref", on)
#define mipi_dsi_ll_reset_register(i)                ((void)0)
#define mipi_dsi_ll_set_dpi_clock_source(i, s)       ((void)0)
#define mipi_dsi_ll_set_phy_config_clock_source(i, s) ((void)0)
#define mipi_dsi_ll_set_phy_pllref_clock_source(i, s) ((void)0)
#define mipi_dsi_ll_set_phy_pll_ref_clock_div(i, d)  ((void)0)
extern uint32_t g_pixel_div;
#define mipi_dsi_ll_set_dpi_clock_div(i, d)          (g_pixel_div = (d))
