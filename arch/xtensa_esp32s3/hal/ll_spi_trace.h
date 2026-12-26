#pragma once

/*
 * Bench builds only (src/diag/io_bench.c): what the ESP32's controller holds around each of the
 * first transfers of a read, and other ways to set the DMA up, chosen by ll_spi_dbg. Included by
 * ll_spi_xfer.h.
 */

enum {
    LL_SPI_DBG_FIFO_ONLY    = 1,
    LL_SPI_DBG_NO_DMA_RESET = 2,
    LL_SPI_DBG_RESETS_FIRST = 4,    /* every DMA reset before the first link starts */
    LL_SPI_DBG_CS0          = 8,    /* the controller's own CS0 active inside, routed nowhere, one clock of hold */
    LL_SPI_DBG_OTHER_TX     = 16,   /* the 0xFF sent come from another buffer */
    LL_SPI_DBG_NO_MOSI      = 32,
    LL_SPI_DBG_WAIT_EOF     = 64,   /* the receive DMA's own end is awaited */
    LL_SPI_DBG_POLL         = 128,  /* no interrupt */
    LL_SPI_DBG_LINK_ZERO    = 256,  /* the receive link's auto_ret bit cleared with the rest of it */
    LL_SPI_DBG_CHANNEL_1    = 512,  /* the DMA channel ESP-IDF gives to SPI3 */
    LL_SPI_DBG_ALL_DMA      = 1024, /* short transfers too, as ESP-IDF */
    LL_SPI_DBG_SYNC_RESET   = 2048,
};

#define LL_SPI_TRACE_LEN  6u
#define LL_SPI_TRACE_REGS 17u

typedef struct {
    uint16_t n;
    uint8_t  dma, sleep;
    uint32_t us, cmd, slave, w0, raw, status, desc, eof_at, desc_at;
} ll_spi_trace_t;

extern unsigned       ll_spi_dbg;
extern unsigned       ll_spi_trace_n;
extern ll_spi_trace_t ll_spi_trace[LL_SPI_TRACE_LEN];
extern uint32_t       ll_spi_trace_regs[LL_SPI_TRACE_REGS];
extern uint8_t       *ll_spi_trace_ff;       /* 512 bytes of 0xFF the DMA reaches, then 64 of scratch */
#define LL_SPI_DBG(f) (ll_spi_dbg & (f))

#if !SOC_GDMA_SUPPORTED
static inline void ll_spi_trace_start(ll_spi_t *s, size_t n, bool dma, bool sleep)
{
    spi_dev_t *hw = s->hw;
    if (dma && n > 64) {
        const uint32_t r[LL_SPI_TRACE_REGS] = {
            hw->user.val, hw->user1.val, hw->user2.val, hw->ctrl.val, hw->ctrl1.val, hw->ctrl2.val,
            hw->clock.val, hw->pin.val, hw->slave.val, hw->slave1.val, hw->mosi_dlen.val, hw->miso_dlen.val,
            hw->dma_conf.val, hw->dma_out_link.val, hw->dma_in_link.val, hw->ext2.val,
            DPORT_REG_READ(DPORT_SPI_DMA_CHAN_SEL_REG),
        };
        memcpy(ll_spi_trace_regs, r, sizeof r);
    }
    if (ll_spi_trace_n < LL_SPI_TRACE_LEN && dma && n > 64) {
        ll_spi_trace_t *t = &ll_spi_trace[ll_spi_trace_n];
        *t = (ll_spi_trace_t){ .n = (uint16_t)n, .dma = dma, .sleep = sleep };
        hw->dma_int_clr.val = 0xFFFFFFFFu;
        t->us = (uint32_t)s->env->now_us();
    }
}

static inline void ll_spi_trace_done(ll_spi_t *s, size_t n, bool dma)
{
    spi_dev_t *hw = s->hw;
    if (dma && LL_SPI_DBG(LL_SPI_DBG_WAIT_EOF))
        for (unsigned i = 0; i < 10000 && !hw->dma_int_raw.in_suc_eof; i++) { }
    if (ll_spi_trace_n < LL_SPI_TRACE_LEN && dma && n > 64) {
        ll_spi_trace_t *t = &ll_spi_trace[ll_spi_trace_n++];
        t->cmd    = hw->cmd.val;
        t->us     = (uint32_t)s->env->now_us() - t->us;
        t->slave  = hw->slave.val;
        t->w0     = hw->data_buf[0];
        t->raw    = hw->dma_int_raw.val;
        t->status = hw->dma_status.val;
        memcpy(&t->desc, &s->rx[0].dw0, 4);
        t->eof_at  = hw->dma_in_suc_eof_des_addr;
        t->desc_at = (uint32_t)(uintptr_t)s->rx;
    }
}

/* True when it has armed the DMA itself. */
static inline bool ll_spi_trace_arm(ll_spi_t *s, const uint8_t **tx, uint8_t *rx, size_t n)
{
    spi_dev_t *hw = s->hw;
    spi_ll_master_select_cs(hw, LL_SPI_DBG(LL_SPI_DBG_CS0) ? 0 : -1);
    spi_ll_master_set_cs_hold(hw, LL_SPI_DBG(LL_SPI_DBG_CS0) ? 1 : 0);
    if (rx && LL_SPI_DBG(LL_SPI_DBG_OTHER_TX) && n <= 512) *tx = ll_spi_trace_ff;
    if (rx && LL_SPI_DBG(LL_SPI_DBG_NO_MOSI)) *tx = NULL;
    if (hw == &SPI3) {
        uint32_t sel = DPORT_REG_READ(DPORT_SPI_DMA_CHAN_SEL_REG);
        uint32_t want = (sel & ~0x30u) | (LL_SPI_DBG(LL_SPI_DBG_CHANNEL_1) ? 0x10u : 0x20u);
        if (want != sel) DPORT_REG_WRITE(DPORT_SPI_DMA_CHAN_SEL_REG, want);
    }
    if (LL_SPI_DBG(LL_SPI_DBG_SYNC_RESET)) {
        hw->slave.sync_reset = 1;
        hw->slave.sync_reset = 0;
    }
    if (!LL_SPI_DBG(LL_SPI_DBG_RESETS_FIRST)) return false;
    if (rx) ll_spi_link(s->rx, rx, n, true);
    if (*tx) ll_spi_link(s->tx, *tx, n, false);
    spi_dma_ll_rx_reset(hw, 0);
    spi_dma_ll_tx_reset(hw, 0);
    spi_ll_dma_rx_fifo_reset(hw);
    spi_dma_ll_rx_start(hw, 0, rx ? (lldesc_t *)s->rx : NULL);
    if (*tx) spi_dma_ll_tx_start(hw, 0, (lldesc_t *)s->tx);
    s->dma_armed = true;
    return true;
}
#endif
