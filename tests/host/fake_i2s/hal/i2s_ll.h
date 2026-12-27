#pragma once
/* The I2S names hal_i2s.c calls; the model keeps the format, the dividers and the run state. */
#include <stdbool.h>
#include <stdint.h>
typedef struct { uint32_t integer, denominator, numerator; } hal_utils_clk_div_t;
typedef enum { I2S_STD_SLOT_LEFT = 1, I2S_STD_SLOT_RIGHT, I2S_STD_SLOT_BOTH } i2s_std_slot_mask_t;
#define I2S_CLK_SRC_DEFAULT 6
#define I2S_LL_CLK_FRAC_DIV_N_MAX  256
#define I2S_LL_CLK_FRAC_DIV_AB_MAX 512
typedef struct {
    bool bus, core, clock[2], run[2], mono, std[2];
    hal_utils_clk_div_t mclk[2];
    uint32_t bck[2], eof_num, slot[2];
} i2s_dev_t;
extern i2s_dev_t g_i2s;
#define I2S_LL_GET_HW(n) (&g_i2s)
static inline void i2s_ll_enable_bus_clock(int n, bool e) { (void)n; g_i2s.bus = e; }
static inline void i2s_ll_reset_register(int n) { (void)n; bool b = g_i2s.bus; g_i2s = (i2s_dev_t){ .bus = b }; }
static inline void i2s_ll_enable_core_clock(i2s_dev_t *h, bool e) { h->core = e; }
#define DIRS(dir, k) \
static inline void i2s_ll_##dir##_enable_clock(i2s_dev_t *h) { h->clock[k] = true; } \
static inline void i2s_ll_##dir##_disable_clock(i2s_dev_t *h) { h->clock[k] = false; } \
static inline void i2s_ll_mclk_bind_to_##dir##_clk(i2s_dev_t *h) { (void)h; } \
static inline void i2s_ll_##dir##_clk_set_src(i2s_dev_t *h, int s) { (void)h; (void)s; } \
static inline void i2s_ll_##dir##_set_mclk(i2s_dev_t *h, const hal_utils_clk_div_t *d) { h->mclk[k] = *d; } \
static inline void i2s_ll_##dir##_set_bck_div_num(i2s_dev_t *h, uint32_t v) { h->bck[k] = v; } \
static inline void i2s_ll_##dir##_reset(i2s_dev_t *h) { (void)h; } \
static inline void i2s_ll_##dir##_reset_fifo(i2s_dev_t *h) { (void)h; } \
static inline void i2s_ll_##dir##_set_slave_mod(i2s_dev_t *h, bool e) { (void)h; (void)e; } \
static inline void i2s_ll_##dir##_set_sample_bit(i2s_dev_t *h, uint8_t c, int d) { (void)h; (void)c; (void)d; } \
static inline void i2s_ll_##dir##_enable_msb_shift(i2s_dev_t *h, bool e) { (void)h; (void)e; } \
static inline void i2s_ll_##dir##_set_ws_width(i2s_dev_t *h, int v) { (void)h; (void)v; } \
static inline void i2s_ll_##dir##_select_std_slot(i2s_dev_t *h, i2s_std_slot_mask_t m) { h->slot[k] = m; } \
static inline void i2s_ll_##dir##_set_half_sample_bit(i2s_dev_t *h, int v) { (void)h; (void)v; } \
static inline void i2s_ll_##dir##_set_ws_idle_pol(i2s_dev_t *h, bool e) { (void)h; (void)e; } \
static inline void i2s_ll_##dir##_set_bit_order(i2s_dev_t *h, bool e) { (void)h; (void)e; } \
static inline void i2s_ll_##dir##_enable_left_align(i2s_dev_t *h, bool e) { (void)h; (void)e; } \
static inline void i2s_ll_##dir##_enable_big_endian(i2s_dev_t *h, bool e) { (void)h; (void)e; } \
static inline void i2s_ll_##dir##_enable_std(i2s_dev_t *h) { h->std[k] = true; } \
static inline void i2s_ll_##dir##_start(i2s_dev_t *h) { h->run[k] = true; } \
static inline void i2s_ll_##dir##_stop(i2s_dev_t *h) { h->run[k] = false; }
DIRS(tx, 1)
DIRS(rx, 0)
static inline void i2s_ll_tx_enable_mono_mode(i2s_dev_t *h, bool e) { h->mono = e; }
static inline void i2s_ll_rx_enable_mono_mode(i2s_dev_t *h, bool e) { (void)h; (void)e; }
static inline void i2s_ll_tx_set_skip_mask(i2s_dev_t *h, bool e) { (void)h; (void)e; }
static inline void i2s_ll_share_bck_ws(i2s_dev_t *h, bool e) { (void)h; (void)e; }
static inline void i2s_ll_rx_set_eof_num(i2s_dev_t *h, int n) { h->eof_num = (uint32_t)n; }
