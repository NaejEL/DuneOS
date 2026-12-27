#pragma once
#include "hal/ppa_types.h"
#include "ll_idf.h"
#define PPA_LL_GET_HW 0
enum { PPA_LL_MEM_LP_MODE_SHUT_DOWN, PPA_LL_SRM_MB_SIZE_16_16 };
extern int g_srm_resets;
extern struct srm_regs { int in, out, turn, xi, xf, yi, yf, mx, my, plain; } g_srm;
void fake_srm_start(void);
#define ppa_ll_enable_bus_clock(on)             fake_gate("ppa", on)
#define ppa_ll_srm_reset(d)                     (g_srm_resets++)
#define ppa_ll_srm_start(d)                     fake_srm_start()
#define ppa_ll_srm_set_rx_color_mode(d, m)      (g_srm.in = (m))
#define ppa_ll_srm_set_tx_color_mode(d, m)      (g_srm.out = (m))
#define ppa_ll_srm_set_rotation_angle(d, a)     (g_srm.turn = (a))
#define ppa_ll_srm_set_scaling_x(d, i, f)       (g_srm.xi = (i), g_srm.xf = (f))
#define ppa_ll_srm_set_scaling_y(d, i, f)       (g_srm.yi = (i), g_srm.yf = (f))
#define ppa_ll_srm_enable_mirror_x(d, on)       (g_srm.mx = (on))
#define ppa_ll_srm_enable_mirror_y(d, on)       (g_srm.my = (on))
#define ppa_ll_srm_bypass_mb_order(d, on)       (g_srm.plain = (on))
#define ppa_ll_srm_get_dma_dscr_port_mode_block_size(d, m, s, w, h) (*(w) = 18, *(h) = 18)
#define ppa_ll_reset_register()                 ((void)0)
#define ppa_ll_mem_power_by_pmu(d)              ((void)0)
#define ppa_ll_mem_set_low_power_mode(d, m)     ((void)0)
#define ppa_ll_srm_enable_rx_byte_swap(d, on)   ((void)0)
#define ppa_ll_srm_enable_rx_rgb_swap(d, on)    ((void)0)
#define ppa_ll_srm_configure_rx_alpha(d, m, v)  ((void)0)
