#pragma once

/* Bench builds only (src/diag/io_bench.c): the ways ll_spi_dbg lets the bench read a sector on the
 * ESP32. Included by ll_spi_xfer.h. */

enum {
    LL_SPI_DBG_FIFO_ONLY  = 1,
    LL_SPI_DBG_CHANNEL_1  = 2,
    LL_SPI_DBG_KEPT       = 4,    /* the DMA channel stays selected during the short transfers */
    LL_SPI_DBG_DMA_RESET  = 8,    /* both channels reset before a DMA transfer that follows a short one */
    LL_SPI_DBG_CTRL_RESET = 16,   /* the controller, likewise */
};

extern unsigned ll_spi_dbg;
extern unsigned ll_spi_dbg_dma;   /* DMA transfers since the bench zeroed it */
#define LL_SPI_DBG(f) (ll_spi_dbg & (f))

#if !SOC_GDMA_SUPPORTED
static inline void ll_spi_trace_run(ll_spi_t *s, size_t n, bool dma)
{
    static bool was_dma;
    if (dma && !was_dma && LL_SPI_DBG(LL_SPI_DBG_DMA_RESET))
        LL_PERIPH_ATOMIC() { spi_dma_ll_reset_register(SPI3_HOST); }
    if (dma && !was_dma && LL_SPI_DBG(LL_SPI_DBG_CTRL_RESET)) {
        const ll_spi_dev_t *d = s->cur;
        bool armed = s->dma_armed;
        s->env->periph_reset(s->ctx);
        ll_spi_hw_setup(s);
        s->dma_armed = armed;
        ll_spi_use(s, d);
    }
    was_dma = dma;
    if (dma && n > LL_SPI_FIFO) ll_spi_dbg_dma++;
}
#endif
