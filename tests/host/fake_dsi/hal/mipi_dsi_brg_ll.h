#pragma once
#include <stdbool.h>
#include <stdint.h>
#define MIPI_DSI_LL_GET_BRG(i) 0
#define MIPI_DSI_BRG_HTOTAL_MAX 0xFFF
#define MIPI_DSI_BRG_LL_EVENT_UNDERRUN 1
extern uint32_t g_brg_line[4], g_brg_bits;
extern bool g_brg_on, g_brg_intr;
#define mipi_dsi_brg_ll_enable(d, on)              (g_brg_on = (on))
#define mipi_dsi_brg_ll_enable_interrupt(d, m, on) (g_brg_intr = (on))
#define mipi_dsi_brg_ll_set_horizontal_timing(d, a, b, c, e) (g_brg_line[0] = (a), g_brg_line[1] = (b), g_brg_line[2] = (c), g_brg_line[3] = (e))
#define mipi_dsi_brg_ll_set_num_pixel_bits(d, n)   (g_brg_bits = (n))
#define mipi_dsi_brg_ll_clear_interrupt_status(...) ((void)0)
#define mipi_dsi_brg_ll_reset(...)                 ((void)0)
#define mipi_dsi_brg_ll_set_vertical_timing(...)   ((void)0)
#define mipi_dsi_brg_ll_set_underrun_discard_count(...) ((void)0)
#define mipi_dsi_brg_ll_set_input_color_format(...) ((void)0)
#define mipi_dsi_brg_ll_set_output_color_format(...) ((void)0)
#define mipi_dsi_brg_ll_set_flow_controller(...)   ((void)0)
#define mipi_dsi_brg_ll_set_multi_block_number(...) ((void)0)
#define mipi_dsi_brg_ll_set_burst_len(...)         ((void)0)
#define mipi_dsi_brg_ll_set_empty_threshold(...)   ((void)0)
#define mipi_dsi_brg_ll_update_dpi_config(...)     ((void)0)
#define mipi_dsi_brg_ll_enable_dpi_output(...)     ((void)0)
