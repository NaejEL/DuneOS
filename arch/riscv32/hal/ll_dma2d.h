#pragma once

/*
 * The 2D DMA of the ESP32-P4: rectangles inside pictures, between memory and the engines that work on
 * pixels. The channels are shared out here, once; a new engine takes its own from this list, and one that
 * wants what another has brings a lock with it. Revision 1 of the chip has 3 to an engine and 2 from one.
 */

#include <stdbool.h>
#include <stdint.h>

#include "hal/dma2d_ll.h"
#include "hal/dma2d_types.h"
#include "ll_idf.h"
#include "soc/dma2d_channel.h"

enum {
    LL_DMA2D_TO_SRM       = 2,      /* the engine that scales, rotates and mirrors (ll_ppa.c) */
    LL_DMA2D_FROM_SRM     = 1,
    LL_DMA2D_TO_BLEND_BG  = 1,      /* free: the engine that blends. The two 0 also convert and reorder, */
    LL_DMA2D_TO_BLEND_FG  = 0,      /* which a JPEG coder will want. */
    LL_DMA2D_FROM_BLEND   = 0,
};

#define LL_DMA2D (DMA2D_LL_GET_HW(0))
#define LL_DMA2D_BURST 128

/* The whole block, for its first user and after its last one. */
static inline void ll_dma2d_on(bool on)
{
    if (!on)
        dma2d_ll_hw_enable(LL_DMA2D, false);
    LL_PERIPH_ATOMIC() {
        dma2d_ll_enable_bus_clock(0, on);
        if (on)
            dma2d_ll_reset_register(0);
    }
    if (!on)
        return;
    dma2d_ll_mem_power_by_pmu(LL_DMA2D);
    dma2d_ll_mem_set_low_power_mode(LL_DMA2D, DMA2D_LL_MEM_LP_MODE_SHUT_DOWN);
    dma2d_ll_hw_enable(LL_DMA2D, true);
}

/* Both also end a transfer that will not end by itself; false when the channel does not let go. */
static inline bool ll_dma2d_to_reset(uint32_t ch, uint32_t tries)
{
    dma2d_ll_tx_stop(LL_DMA2D, ch);
    dma2d_ll_tx_abort(LL_DMA2D, ch, true);
    while (!dma2d_ll_tx_is_reset_avail(LL_DMA2D, ch))
        if (tries-- == 0)
            return false;
    dma2d_ll_tx_reset_channel(LL_DMA2D, ch);
    dma2d_ll_tx_abort(LL_DMA2D, ch, false);
    return true;
}

static inline bool ll_dma2d_from_reset(uint32_t ch, uint32_t tries)
{
    dma2d_ll_rx_stop(LL_DMA2D, ch);
    dma2d_ll_rx_abort(LL_DMA2D, ch, true);
    while (!dma2d_ll_rx_is_reset_avail(LL_DMA2D, ch))
        if (tries-- == 0)
            return false;
    dma2d_ll_rx_reset_channel(LL_DMA2D, ch);
    dma2d_ll_rx_abort(LL_DMA2D, ch, false);
    return true;
}

/* A channel that feeds an engine; `by_block` when the engine asks for its own order of squares. */
static inline void ll_dma2d_to_setup(uint32_t ch, dma2d_trigger_peripheral_t engine, int port, bool by_block)
{
    dma2d_ll_tx_connect_to_periph(LL_DMA2D, ch, engine, port);
    dma2d_ll_tx_enable_reorder(LL_DMA2D, ch, false);
    dma2d_ll_tx_enable_dscr_port(LL_DMA2D, ch, by_block);
    dma2d_ll_tx_enable_owner_check(LL_DMA2D, ch, false);
    dma2d_ll_tx_enable_auto_write_back(LL_DMA2D, ch, false);
    dma2d_ll_tx_enable_eof_mode(LL_DMA2D, ch, true);
    dma2d_ll_tx_enable_page_bound_wrap(LL_DMA2D, ch, true);
    dma2d_ll_tx_configure_color_space_conv(LL_DMA2D, ch, DMA2D_CSC_TX_NONE);
    dma2d_ll_tx_enable_descriptor_burst(LL_DMA2D, ch, true);
    dma2d_ll_tx_set_data_burst_length(LL_DMA2D, ch, LL_DMA2D_BURST);
    dma2d_ll_tx_set_macro_block_size(LL_DMA2D, ch, DMA2D_MACRO_BLOCK_SIZE_NONE);
    dma2d_ll_tx_enable_interrupt(LL_DMA2D, ch, UINT32_MAX, false);
    dma2d_ll_tx_clear_interrupt_status(LL_DMA2D, ch, UINT32_MAX);
}

static inline void ll_dma2d_from_setup(uint32_t ch, dma2d_trigger_peripheral_t engine, int port, bool by_block)
{
    dma2d_ll_rx_connect_to_periph(LL_DMA2D, ch, engine, port);
    dma2d_ll_rx_enable_reorder(LL_DMA2D, ch, false);
    dma2d_ll_rx_enable_dscr_port(LL_DMA2D, ch, by_block);
    dma2d_ll_rx_enable_owner_check(LL_DMA2D, ch, false);
    dma2d_ll_rx_set_auto_return_owner(LL_DMA2D, ch, DMA2D_DESCRIPTOR_BUFFER_OWNER_CPU);
    dma2d_ll_rx_enable_page_bound_wrap(LL_DMA2D, ch, true);
    if (BIT(ch) & DMA2D_LL_RX_CHANNEL_SUPPORT_CSC_MASK)
        dma2d_ll_rx_configure_color_space_conv(LL_DMA2D, ch, DMA2D_CSC_RX_NONE);
    dma2d_ll_rx_enable_descriptor_burst(LL_DMA2D, ch, true);
    dma2d_ll_rx_set_data_burst_length(LL_DMA2D, ch, LL_DMA2D_BURST);
    dma2d_ll_rx_set_macro_block_size(LL_DMA2D, ch, DMA2D_MACRO_BLOCK_SIZE_NONE);
    dma2d_ll_rx_enable_interrupt(LL_DMA2D, ch, UINT32_MAX, false);
    dma2d_ll_rx_clear_interrupt_status(LL_DMA2D, ch, UINT32_MAX);
}

/* A rectangle (x, y, w, h) of a picture of pic_w by pic_h pixels: the only descriptor of its transfer. */
static inline void ll_dma2d_rect(dma2d_descriptor_t *d, const void *pic, uint32_t pic_w, uint32_t pic_h,
                                 uint32_t x, uint32_t y, uint32_t w, uint32_t h, uint32_t pixel)
{
    *d = (dma2d_descriptor_t){
        .vb_size = h, .hb_length = w, .dma2d_en = 1, .suc_eof = 1, .owner = DMA2D_DESCRIPTOR_BUFFER_OWNER_DMA,
        .va_size = pic_h, .ha_length = pic_w, .pbyte = pixel,
        .y = y, .x = x, .mode = DMA2D_DESCRIPTOR_BLOCK_RW_MODE_SINGLE,
        .buffer = (void *)(uintptr_t)pic,
    };
}
