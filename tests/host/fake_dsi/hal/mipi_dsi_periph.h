#pragma once
#include <stddef.h>
#include <stdint.h>
typedef struct { uint32_t start_mbps, end_mbps; uint8_t hs_freq_range_sel; } soc_mipi_dsi_phy_pll_freq_range_t;
extern const soc_mipi_dsi_phy_pll_freq_range_t soc_mipi_dsi_phy_pll_ranges[];
extern const size_t num_of_soc_mipi_dsi_phy_pll_ranges;
