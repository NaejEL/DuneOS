#pragma once

/*
 * The SPI master transfer engine on hal/spi_ll.h (ADR 085), for the ESP32 and the ESP32-S3.
 *
 * Header only and free of any SDK call but the LL functions, so the host suite compiles this same
 * text against a fake of the controller (tests/host/fake_spi). What touches the SDK (the clock
 * gate, the semaphore, the pads, the chip select) stays in hal_spi.c or comes in through
 * ll_spi_env_t. The caller holds the bus lock and drives the chip select, so a transfer may be cut
 * in pieces nobody on the wire can tell from one.
 *
 * Up to 64 bytes go through the controller's own buffer, longer ones through DMA. The DMA of both
 * chips reads and writes internal DRAM here, and writes whole aligned words: the head and the tail
 * of a misaligned receive go through the controller's buffer, and memory the DMA does not reach
 * (PSRAM, flash) through the bounce buffer.
 */

#include <errno.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#ifndef LL_SPI_HOST_TEST
#include "ll_idf.h"
#endif

#include "hal/dma_types.h"
#include "hal/spi_ll.h"
#include "soc/soc_caps.h"

#if SOC_GDMA_SUPPORTED
#include "hal/gdma_ll.h"
#endif

#define LL_SPI_FIFO         64u
#define LL_SPI_DESCS        2u
#define LL_SPI_DESC_BYTES   4092u
#define LL_SPI_DMA_MAX      (LL_SPI_DESCS * LL_SPI_DESC_BYTES)
#define LL_SPI_BOUNCE       512u
/* Below this wire time a task switch costs more than the wait. */
#define LL_SPI_POLL_US      60u
/* Over the wire time: the interrupt is not served while a flash erase has the cache off. */
#define LL_SPI_SLACK_MS     200u

typedef struct {
    /* 1 when woken by the interrupt, 0 when ms ran out. */
    int      (*wait)(void *ctx, uint32_t ms);
    uint64_t (*now_us)(void);
    /* Reset the controller's registers (clock gate and reset line, under the RCC lock). */
    void     (*periph_reset)(void *ctx);
    bool     (*dma_reaches)(const void *p, size_t n);
    /* LL_SPI_BOUNCE bytes of DMA memory, NULL when there is none: the transfer then goes through
     * the controller's buffer, slower. */
    uint8_t *(*bounce)(void *ctx);
} ll_spi_env_t;

typedef struct {
    spi_ll_clock_val_t clock;
    uint32_t           hz;           /* the real rate */
    uint8_t            mode;
    uint8_t            miso_delay;
} ll_spi_dev_t;

typedef struct {
    dma_descriptor_align4_t tx[LL_SPI_DESCS];
    dma_descriptor_align4_t rx[LL_SPI_DESCS];
    spi_dev_t          *hw;
    const ll_spi_env_t *env;
    void               *ctx;
    const ll_spi_dev_t *cur;         /* whose settings the controller holds */
    int8_t              dma_tx;      /* GDMA channels; unused on the ESP32 */
    int8_t              dma_rx;
    bool                dma_armed;
} ll_spi_t;

/* On a controller just reset: one data line and no address phase are its reset values. */
static __attribute__((noinline)) void ll_spi_hw_setup(ll_spi_t *s)
{
    spi_dev_t *hw = s->hw;
    spi_ll_master_init(hw);
    spi_ll_disable_int(hw);
    spi_ll_set_mosi_delay(hw, 0, 0);
    spi_ll_set_command_bitlen(hw, 0);
    spi_ll_set_addr_bitlen(hw, 0);
    spi_ll_set_dummy(hw, 0);
    spi_ll_set_half_duplex(hw, false);
    spi_ll_set_sio_mode(hw, 0);
    spi_ll_set_tx_lsbfirst(hw, false);
    spi_ll_set_rx_lsbfirst(hw, false);
    spi_ll_master_set_cs_setup(hw, 0);
    spi_ll_master_set_cs_hold(hw, 0);
    spi_ll_master_select_cs(hw, -1);
    spi_ll_master_keep_cs(hw, 0);
#if !SOC_GDMA_SUPPORTED
    spi_dma_ll_tx_enable_burst_data(hw, 0, true);
    spi_dma_ll_tx_enable_burst_desc(hw, 0, true);
    spi_dma_ll_rx_enable_burst_data(hw, 0, true);
    spi_dma_ll_rx_enable_burst_desc(hw, 0, true);
#endif
    spi_ll_apply_config(hw);
    s->cur = NULL;
    s->dma_armed = false;
}

/* The device's clock, polarity and phase, applied before its chip select falls: the clock line is
 * at the new idle level by then. */
static inline void ll_spi_use(ll_spi_t *s, const ll_spi_dev_t *d)
{
    if (s->cur == d)
        return;
    spi_ll_master_set_clock_by_reg(s->hw, &d->clock);
    spi_ll_master_set_mode(s->hw, d->mode);
    spi_ll_set_miso_delay(s->hw, d->miso_delay, 0);
    spi_ll_apply_config(s->hw);
    s->cur = d;
}

static inline void ll_spi_link(dma_descriptor_align4_t *d, const uint8_t *p, size_t n, bool rx)
{
    for (size_t i = 0; n; i++) {
        size_t c = n > LL_SPI_DESC_BYTES ? LL_SPI_DESC_BYTES : n;
        d[i].dw0.size = rx ? (c + 3u) & ~(size_t)3u : c;
        d[i].dw0.length = rx ? 0 : c;
        d[i].dw0.suc_eof = n == c;
        d[i].dw0.owner = DMA_DESCRIPTOR_BUFFER_OWNER_DMA;
        d[i].buffer = (void *)p;
        d[i].next = n == c ? NULL : &d[i + 1];
        p += c;
        n -= c;
    }
}

#ifdef IO_BENCH
#include "ll_spi_trace.h"
#else
#define LL_SPI_DBG(f) 0
#endif

/* The order of ESP-IDF 6.1.1's driver (spi_master.c, s_spi_dma_prepare_data): receive first. */
static inline void ll_spi_dma_arm(ll_spi_t *s, const uint8_t *tx, uint8_t *rx, size_t n)
{
    spi_dev_t *hw = s->hw;
#if defined(IO_BENCH) && !SOC_GDMA_SUPPORTED
    if (ll_spi_trace_arm(s, &tx, rx, n)) return;
#endif
    if (rx) {
        ll_spi_link(s->rx, rx, n, true);
#if SOC_GDMA_SUPPORTED
        gdma_ll_rx_reset_channel(GDMA_LL_GET_HW(0), (uint32_t)s->dma_rx);
#else
        spi_dma_ll_rx_reset(hw, 0);
#endif
        spi_ll_dma_rx_fifo_reset(hw);
        spi_ll_infifo_full_clr(hw);
        spi_ll_dma_rx_enable(hw, true);
#if SOC_GDMA_SUPPORTED
        gdma_ll_rx_set_desc_addr(GDMA_LL_GET_HW(0), (uint32_t)s->dma_rx, (uint32_t)(uintptr_t)s->rx);
        gdma_ll_rx_start(GDMA_LL_GET_HW(0), (uint32_t)s->dma_rx);
    }
#else
        spi_dma_ll_rx_start(hw, 0, (lldesc_t *)s->rx);
    } else {
        /* Silicon revisions 0 and 1 stall a full-duplex transmit whose receive DMA never ran. */
        spi_dma_ll_rx_start(hw, 0, NULL);
    }
#endif
    if (tx) {
        ll_spi_link(s->tx, tx, n, false);
#if SOC_GDMA_SUPPORTED
        gdma_ll_tx_reset_channel(GDMA_LL_GET_HW(0), (uint32_t)s->dma_tx);
#else
        spi_dma_ll_tx_reset(hw, 0);
#endif
        spi_ll_dma_tx_fifo_reset(hw);
        spi_ll_outfifo_empty_clr(hw);
        spi_ll_dma_tx_enable(hw, true);
#if SOC_GDMA_SUPPORTED
        gdma_ll_tx_set_desc_addr(GDMA_LL_GET_HW(0), (uint32_t)s->dma_tx, (uint32_t)(uintptr_t)s->tx);
        gdma_ll_tx_start(GDMA_LL_GET_HW(0), (uint32_t)s->dma_tx);
#else
        spi_dma_ll_tx_start(hw, 0, (lldesc_t *)s->tx);
#endif
    }
    s->dma_armed = true;
}

/* The controller takes its data from the DMA for as long as a link is started, so the next short
 * transfer would not see its own buffer. On the ESP32 the DMA is part of the controller and is
 * reset too, once its links are cleared, or it may keep the receive side. */
static inline void ll_spi_dma_disarm(ll_spi_t *s)
{
    if (!s->dma_armed)
        return;
#if SOC_GDMA_SUPPORTED
    spi_ll_dma_tx_enable(s->hw, false);
    spi_ll_dma_rx_enable(s->hw, false);
#else
    /* auto_ret is 1 at reset and ESP-IDF leaves it so. */
    s->hw->dma_out_link.val = 0;
    s->hw->dma_in_link.val = LL_SPI_DBG(LL_SPI_DBG_LINK_ZERO) ? 0 : 1u << 20;
    if (LL_SPI_DBG(LL_SPI_DBG_NO_DMA_RESET))
        return;
    spi_dma_ll_rx_reset(s->hw, 0);
    spi_dma_ll_tx_reset(s->hw, 0);
    spi_ll_dma_rx_fifo_reset(s->hw);
#endif
    s->dma_armed = false;
}

static inline void ll_spi_fifo_load(spi_dev_t *hw, const uint8_t *tx, size_t n)
{
    for (size_t i = 0; i < n; i += 4) {
        uint32_t w = 0xFFFFFFFFu;
        memcpy(&w, tx + i, n - i < 4 ? n - i : 4);
        hw->data_buf[i / 4] = w;
    }
}

static inline int ll_spi_wait_done(ll_spi_t *s, bool sleep, uint32_t wire_us)
{
    if (sleep) {
        uint32_t ms = 2u * (wire_us / 1000u) + LL_SPI_SLACK_MS;
        while (!spi_ll_usr_is_done(s->hw)) {
            if (!s->env->wait(s->ctx, ms))
                return spi_ll_usr_is_done(s->hw) ? 0 : -ETIMEDOUT;
        }
        return 0;
    }
    uint64_t end = s->env->now_us() + 2u * wire_us + LL_SPI_SLACK_MS * 1000u;
    while (!spi_ll_usr_is_done(s->hw)) {
        if (s->env->now_us() > end)
            return spi_ll_usr_is_done(s->hw) ? 0 : -ETIMEDOUT;
    }
    return 0;
}

static __attribute__((noinline)) int ll_spi_run(ll_spi_t *s, const uint8_t *tx, uint8_t *rx, size_t n, bool dma)
{
    spi_dev_t *hw = s->hw;
    uint32_t wire_us = (uint32_t)((uint64_t)n * 8000000u / s->cur->hz);
    bool sleep = wire_us > LL_SPI_POLL_US && !LL_SPI_DBG(LL_SPI_DBG_POLL);

    spi_ll_clear_int_stat(hw);
    spi_ll_set_mosi_bitlen(hw, n * 8);
    spi_ll_set_miso_bitlen(hw, n * 8);
    if (dma) {
        ll_spi_dma_arm(s, tx, rx, n);
    } else {
        ll_spi_dma_disarm(s);
        spi_ll_cpu_tx_fifo_reset(hw);
        spi_ll_cpu_rx_fifo_reset(hw);
        if (tx)
            ll_spi_fifo_load(hw, tx, n);
    }
    spi_ll_enable_mosi(hw, tx != NULL);
    spi_ll_enable_miso(hw, rx != NULL);
    spi_ll_apply_config(hw);
    if (sleep)
        spi_ll_enable_int(hw);
#if defined(IO_BENCH) && !SOC_GDMA_SUPPORTED
    ll_spi_trace_start(s, n, dma, sleep);
#endif
    spi_ll_user_start(hw);

    int rc = ll_spi_wait_done(s, sleep, wire_us);
#if defined(IO_BENCH) && !SOC_GDMA_SUPPORTED
    ll_spi_trace_done(s, n, dma);
#endif
    if (sleep)
        spi_ll_disable_int(hw);
    if (rc != 0) {
        s->env->periph_reset(s->ctx);
#if SOC_GDMA_SUPPORTED
        gdma_ll_rx_reset_channel(GDMA_LL_GET_HW(0), (uint32_t)s->dma_rx);
        gdma_ll_tx_reset_channel(GDMA_LL_GET_HW(0), (uint32_t)s->dma_tx);
#endif
        ll_spi_hw_setup(s);
        return rc;
    }
    if (rx && !dma)
        spi_ll_read_buffer(hw, rx, n * 8);
    return 0;
}

/* Full duplex: tx or rx may be NULL, not both, and may be the same buffer. The device must be
 * the current one (ll_spi_use) and its chip select low. 0 or -errno. */
static inline int ll_spi_xfer(ll_spi_t *s, const uint8_t *tx, uint8_t *rx, size_t len)
{
    while (len) {
        size_t n = len;
        int rc;
#ifdef IO_BENCH
        if (LL_SPI_DBG(LL_SPI_DBG_FIFO_ONLY) && n > LL_SPI_FIFO) n = LL_SPI_FIFO;
        if (LL_SPI_DBG(LL_SPI_DBG_ALL_DMA) && n <= LL_SPI_FIFO) {
            uint8_t *b = ll_spi_trace_ff + 512;
            if (tx) memcpy(b, tx, n);
            rc = ll_spi_run(s, tx ? b : NULL, rx ? b : NULL, n, true);
            if (rc == 0 && rx) memcpy(rx, b, n);
        } else
#endif
        if (n <= LL_SPI_FIFO) {
            rc = ll_spi_run(s, tx, rx, n, false);
        } else if ((!tx || s->env->dma_reaches(tx, n)) && (!rx || s->env->dma_reaches(rx, n))) {
            size_t head = rx ? (4u - ((uintptr_t)rx & 3u)) & 3u : 0;
            if (head) {
                n = head;
                rc = ll_spi_run(s, tx, rx, n, false);
            } else {
                if (n > LL_SPI_DMA_MAX) n = LL_SPI_DMA_MAX;
                if (rx) n &= ~(size_t)3u;
                rc = ll_spi_run(s, tx, rx, n, true);
            }
        } else {
            uint8_t *b = s->env->bounce(s->ctx);
            if (!b) {
                n = LL_SPI_FIFO;
                rc = ll_spi_run(s, tx, rx, n, false);
            } else {
                if (n > LL_SPI_BOUNCE) n = LL_SPI_BOUNCE;
                if (rx) n &= ~(size_t)3u;
                if (tx) memcpy(b, tx, n);
                rc = ll_spi_run(s, tx ? b : NULL, rx ? b : NULL, n, true);
                if (rc == 0 && rx) memcpy(rx, b, n);
            }
        }
        if (rc != 0)
            return rc;
        if (tx) tx += n;
        if (rx) rx += n;
        len -= n;
    }
    return 0;
}

/* From the interrupt handler: true when the transfer is over and its waiter is to be woken. The
 * done flag stays set, the waiter reads it. */
static inline bool ll_spi_isr(ll_spi_t *s)
{
    if (!spi_ll_usr_is_done(s->hw))
        return false;
    spi_ll_disable_int(s->hw);
    return true;
}
