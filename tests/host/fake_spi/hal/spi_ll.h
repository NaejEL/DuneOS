#pragma once
/*
 * A fake of the SPI controller for test_hal_ll_spi.c: the LL functions ll_spi_xfer.h calls, over a
 * controller that moves the bytes when it is started and counts what the hardware would not
 * forgive. FAKE_S3 or FAKE_ESP32 picks how the DMA is attached.
 */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "hal/dma_types.h"
#include "soc/soc_caps.h"

typedef uint32_t spi_ll_clock_val_t;
typedef union { uint32_t val; } fake_link_t;

typedef struct {
    uint32_t data_buf[16];
    fake_link_t dma_out_link, dma_in_link;       /* the ESP32's; non-zero: started */
    bool dma_selected;
    bool rx_held;                                /* the receive DMA ran and was not reset since */
    uint32_t clock, mode, miso_delay, applied_clock, applied_mode;
    size_t mosi_bits, miso_bits;
    bool mosi, miso, dma_tx, dma_rx, int_en, done, set_up;
    const lldesc_t *tx_desc, *rx_desc;
    int looks;
    int resets;
} spi_dev_t;

/* the world of the test */
extern void     fake_viol(const char *what);
extern bool     fake_dma_reaches(const void *p, size_t n);
extern uint8_t  fake_wire(uint8_t out);           /* the device's answer to one byte */
extern bool     fake_hang(void);                  /* this start never ends */
extern const lldesc_t *fake_desc_at(uint32_t addr);

static inline void spi_ll_master_init(spi_dev_t *hw) { hw->set_up = true; }
static inline void spi_ll_disable_int(spi_dev_t *hw) { hw->int_en = false; }
static inline void spi_ll_enable_int(spi_dev_t *hw) { hw->int_en = true; }
static inline void spi_ll_clear_int_stat(spi_dev_t *hw) { hw->done = false; }
/* Over at the third look, or when the interrupt is waited for. */
static inline bool spi_ll_usr_is_done(spi_dev_t *hw)
{
    if (hw->looks && --hw->looks == 0) hw->done = true;
    return hw->done;
}
static inline void spi_ll_set_mosi_delay(spi_dev_t *hw, int m, int n) { (void)hw; (void)m; (void)n; }
static inline void spi_ll_set_miso_delay(spi_dev_t *hw, int m, int n) { hw->miso_delay = (uint32_t)m; (void)n; }
static inline void spi_ll_set_command_bitlen(spi_dev_t *hw, int n) { (void)hw; (void)n; }
static inline void spi_ll_set_addr_bitlen(spi_dev_t *hw, int n) { (void)hw; (void)n; }
static inline void spi_ll_set_dummy(spi_dev_t *hw, int n) { (void)hw; (void)n; }
static inline void spi_ll_set_half_duplex(spi_dev_t *hw, bool on) { (void)hw; if (on) fake_viol("half duplex"); }
static inline void spi_ll_set_sio_mode(spi_dev_t *hw, int on) { (void)hw; (void)on; }
static inline void spi_ll_set_tx_lsbfirst(spi_dev_t *hw, bool on) { (void)hw; (void)on; }
static inline void spi_ll_set_rx_lsbfirst(spi_dev_t *hw, bool on) { (void)hw; (void)on; }
static inline void spi_ll_master_set_cs_setup(spi_dev_t *hw, uint8_t n) { (void)hw; (void)n; }
static inline void spi_ll_master_set_cs_hold(spi_dev_t *hw, int n) { (void)hw; (void)n; }
static inline void spi_ll_master_select_cs(spi_dev_t *hw, int cs) { (void)hw; if (cs >= 0) fake_viol("hardware chip select"); }
static inline void spi_ll_master_keep_cs(spi_dev_t *hw, int on) { (void)hw; (void)on; }
static inline void spi_ll_master_set_clock_by_reg(spi_dev_t *hw, const spi_ll_clock_val_t *v) { hw->clock = *v; }
static inline void spi_ll_master_set_mode(spi_dev_t *hw, uint8_t m) { hw->mode = m; }
static inline void spi_ll_apply_config(spi_dev_t *hw) { hw->applied_clock = hw->clock; hw->applied_mode = hw->mode; }
static inline void spi_ll_set_mosi_bitlen(spi_dev_t *hw, size_t n) { hw->mosi_bits = n; }
static inline void spi_ll_set_miso_bitlen(spi_dev_t *hw, size_t n) { hw->miso_bits = n; }
static inline void spi_ll_enable_mosi(spi_dev_t *hw, int on) { hw->mosi = on; }
static inline void spi_ll_enable_miso(spi_dev_t *hw, int on) { hw->miso = on; }
static inline void spi_ll_cpu_tx_fifo_reset(spi_dev_t *hw) { (void)hw; }
static inline void spi_ll_cpu_rx_fifo_reset(spi_dev_t *hw) { (void)hw; }
static inline void spi_ll_dma_rx_fifo_reset(spi_dev_t *hw) { (void)hw; }
static inline void spi_ll_dma_tx_fifo_reset(spi_dev_t *hw) { (void)hw; }
static inline void spi_ll_infifo_full_clr(spi_dev_t *hw) { (void)hw; }
static inline void spi_ll_outfifo_empty_clr(spi_dev_t *hw) { (void)hw; }
#ifdef FAKE_S3
static inline void spi_ll_dma_rx_enable(spi_dev_t *hw, bool on) { hw->dma_rx = on; }
static inline void spi_ll_dma_tx_enable(spi_dev_t *hw, bool on) { hw->dma_tx = on; }
#else
static inline void spi_ll_dma_rx_enable(spi_dev_t *hw, bool on) { (void)hw; (void)on; }
static inline void spi_ll_dma_tx_enable(spi_dev_t *hw, bool on) { (void)hw; (void)on; }
/* With its link still started the DMA goes on after the reset. */
static inline void spi_dma_ll_rx_reset(spi_dev_t *hw, uint32_t c) { (void)c; if (!hw->dma_in_link.val) hw->rx_held = false; }
static inline void spi_dma_ll_tx_reset(spi_dev_t *hw, uint32_t c) { (void)hw; (void)c; }
static inline void spi_dma_ll_rx_start(spi_dev_t *hw, uint32_t c, lldesc_t *d) { (void)c; hw->rx_desc = d; hw->dma_in_link.val = 1; hw->rx_held = true; }
static inline void spi_dma_ll_tx_start(spi_dev_t *hw, uint32_t c, lldesc_t *d) { (void)c; hw->tx_desc = d; hw->dma_out_link.val = 1; }
static inline void spi_dma_ll_tx_enable_burst_data(spi_dev_t *hw, uint32_t c, bool on) { (void)hw; (void)c; (void)on; }
static inline void spi_dma_ll_tx_enable_burst_desc(spi_dev_t *hw, uint32_t c, bool on) { (void)hw; (void)c; (void)on; }
static inline void spi_dma_ll_rx_enable_burst_data(spi_dev_t *hw, uint32_t c, bool on) { (void)hw; (void)c; (void)on; }
static inline void spi_dma_ll_rx_enable_burst_desc(spi_dev_t *hw, uint32_t c, bool on) { (void)hw; (void)c; (void)on; }
#endif
static inline void spi_ll_read_buffer(spi_dev_t *hw, uint8_t *p, size_t bits) { memcpy(p, hw->data_buf, bits / 8); }

static inline size_t fake_chain(const lldesc_t *d, uint8_t **at, size_t max, bool rx)
{
    size_t n = 0;
    for (; d; d = d->next) {
        if (!d->dw0.owner) fake_viol("a descriptor the DMA does not own");
        if (!fake_dma_reaches(d->buffer, d->dw0.size)) fake_viol("a buffer the DMA does not reach");
        if (rx && (((uintptr_t)d->buffer | d->dw0.size) & 3u)) fake_viol("a misaligned receive");
        if (!d->dw0.size) fake_viol("an empty descriptor");
        if ((d->next == NULL) != (d->dw0.suc_eof == 1)) fake_viol("the end mark is not on the last descriptor");
        for (size_t i = 0; i < d->dw0.size; i++) if (n < max) at[n++] = (uint8_t *)d->buffer + i;
    }
    return n;
}

static inline void spi_ll_user_start(spi_dev_t *hw)
{
    static uint8_t *tx_at[16384], *rx_at[16384];
    size_t n = hw->mosi_bits / 8;
    if (!hw->set_up) fake_viol("started before it was set up");
    if (hw->done) fake_viol("started with the done flag set");
    if (hw->applied_clock != hw->clock || hw->applied_mode != hw->mode) fake_viol("settings not applied");
    if (n == 0 || hw->mosi_bits % 8 || hw->miso_bits != hw->mosi_bits) fake_viol("length");
    if (!hw->mosi && !hw->miso) fake_viol("nothing to move");
#ifdef FAKE_S3
    bool dma = hw->dma_tx || hw->dma_rx;
#else
    bool dma = hw->dma_out_link.val || hw->dma_in_link.val;
#endif
    if (dma) {
        if (hw->mosi && fake_chain(hw->tx_desc, tx_at, 16384, false) != n) fake_viol("transmit chain length");
        if (hw->miso && fake_chain(hw->rx_desc, rx_at, 16384, true) != n) fake_viol("receive chain length");
    } else if (n > 64) {
        fake_viol("more than the controller's buffer");
        n = 64;
    }
    if (fake_hang()) return;
#ifndef FAKE_S3
    if (!dma && hw->miso && hw->rx_held) fake_viol("the receive DMA still takes the data");
    if (dma != hw->dma_selected) fake_viol(dma ? "no DMA channel" : "a short transfer seen by the DMA channel");
#endif
    uint8_t *w = (uint8_t *)hw->data_buf;
    for (size_t i = 0; i < n; i++) {
        uint8_t in = fake_wire(hw->mosi ? (dma ? *tx_at[i] : w[i]) : 0);
        if (hw->miso) *(dma ? rx_at[i] : &w[i]) = in;
    }
    hw->looks = hw->int_en ? 1000 : 3;
}
