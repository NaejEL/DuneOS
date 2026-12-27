#pragma once

/*
 * The channels of the general DMA controller, and who owns them (ADR 085). One allocator serves the
 * image: DuneOS's drivers call it, and on the ESP32-S3 the ESP-IDF code still in the image lands on it
 * too, because the link sends ESP-IDF's gdma_*() names to ll_gdma.c (arch.cmake). A gdma_*() call
 * ll_gdma.c does not provide is an undefined reference at the link, never a second owner.
 *
 * The transmit and receive halves of a pair are given out separately. On the ESP32-P4 this is the AHB
 * controller; the AXI one is other hardware, and stays ESP-IDF's.
 */

#include <stdbool.h>
#include <stdint.h>

#include "sdkconfig.h"

#include "ll_idf.h"

#include "hal/gdma_channel.h"
#include "hal/gdma_ll.h"
#include "hal/gdma_types.h"
#include "soc/interrupts.h"
#if CONFIG_IDF_TARGET_ESP32P4
#include "hal/ahb_dma_ll.h"
#endif

/* A channel's number, or -1 when none is free. It comes stopped, connected to nothing, its interrupts
 * off, its bursts off, and with the end of a frame reported once the data has left the DMA. */
int  ll_gdma_take(bool tx);
void ll_gdma_give(bool tx, int ch);

/* What the drivers do with a channel, one name for the two register layouts. `periph` is a
 * SOC_GDMA_TRIG_PERIPH_* number; `desc` is the address the DMA sees. */
#if CONFIG_IDF_TARGET_ESP32P4
#define LL_GDMA_HW            AHB_DMA_LL_GET_HW(0)
#define LL_GDMA_TX_IRQ0       ETS_AHB_PDMA_OUT_CH0_INTR_SOURCE
#define LL_GDMA_RX_IRQ0       ETS_AHB_PDMA_IN_CH0_INTR_SOURCE

static inline void ll_gdma_connect(bool tx, int ch, int periph)
{
    if (tx) ahb_dma_ll_tx_connect_to_periph(LL_GDMA_HW, (uint32_t)ch, periph);
    else    ahb_dma_ll_rx_connect_to_periph(LL_GDMA_HW, (uint32_t)ch, periph);
}
static inline void ll_gdma_disconnect(bool tx, int ch)
{
    if (tx) ahb_dma_ll_tx_disconnect_all(LL_GDMA_HW, (uint32_t)ch);
    else    ahb_dma_ll_rx_disconnect_all(LL_GDMA_HW, (uint32_t)ch);
}
static inline void ll_gdma_reset(bool tx, int ch)
{
    if (tx) ahb_dma_ll_tx_reset_channel(LL_GDMA_HW, (uint32_t)ch);
    else    ahb_dma_ll_rx_reset_channel(LL_GDMA_HW, (uint32_t)ch);
}
static inline void ll_gdma_start(bool tx, int ch, uint32_t desc)
{
    if (tx) {
        ahb_dma_ll_tx_set_desc_addr(LL_GDMA_HW, (uint32_t)ch, desc);
        ahb_dma_ll_tx_start(LL_GDMA_HW, (uint32_t)ch);
    } else {
        ahb_dma_ll_rx_set_desc_addr(LL_GDMA_HW, (uint32_t)ch, desc);
        ahb_dma_ll_rx_start(LL_GDMA_HW, (uint32_t)ch);
    }
}
static inline void ll_gdma_stop(bool tx, int ch)
{
    if (tx) ahb_dma_ll_tx_stop(LL_GDMA_HW, (uint32_t)ch);
    else    ahb_dma_ll_rx_stop(LL_GDMA_HW, (uint32_t)ch);
}
static inline void ll_gdma_bursts(bool tx, int ch, bool data, bool descriptors)
{
    if (tx) {
        ahb_dma_ll_tx_enable_data_burst(LL_GDMA_HW, (uint32_t)ch, data);
        ahb_dma_ll_tx_enable_descriptor_burst(LL_GDMA_HW, (uint32_t)ch, descriptors);
    } else {
        ahb_dma_ll_rx_enable_data_burst(LL_GDMA_HW, (uint32_t)ch, data);
        ahb_dma_ll_rx_enable_descriptor_burst(LL_GDMA_HW, (uint32_t)ch, descriptors);
    }
}
/* The interrupt mask is written outside any lock: a channel has one owner. */
static inline void ll_gdma_intr(bool tx, int ch, uint32_t mask, bool on)
{
    if (tx) ahb_dma_ll_tx_enable_interrupt(LL_GDMA_HW, (uint32_t)ch, mask, on);
    else    ahb_dma_ll_rx_enable_interrupt(LL_GDMA_HW, (uint32_t)ch, mask, on);
}
/* Reads and clears. */
static inline uint32_t ll_gdma_intr_take(bool tx, int ch)
{
    uint32_t st;
    if (tx) {
        st = ahb_dma_ll_tx_get_interrupt_status(LL_GDMA_HW, (uint32_t)ch, false);
        ahb_dma_ll_tx_clear_interrupt_status(LL_GDMA_HW, (uint32_t)ch, st);
    } else {
        st = ahb_dma_ll_rx_get_interrupt_status(LL_GDMA_HW, (uint32_t)ch, false);
        ahb_dma_ll_rx_clear_interrupt_status(LL_GDMA_HW, (uint32_t)ch, st);
    }
    return st;
}
/* The descriptor whose end raised the last end-of-frame interrupt. */
static inline uint32_t ll_gdma_eof_desc(bool tx, int ch)
{
    return tx ? ahb_dma_ll_tx_get_eof_desc_addr(LL_GDMA_HW, (uint32_t)ch)
              : ahb_dma_ll_rx_get_success_eof_desc_addr(LL_GDMA_HW, (uint32_t)ch);
}
#else
#define LL_GDMA_HW            GDMA_LL_GET_HW(0)
#define LL_GDMA_TX_IRQ0       ETS_DMA_OUT_CH0_INTR_SOURCE
#define LL_GDMA_RX_IRQ0       ETS_DMA_IN_CH0_INTR_SOURCE

static inline void ll_gdma_connect(bool tx, int ch, int periph)
{
    if (tx) gdma_ll_tx_connect_to_periph(LL_GDMA_HW, (uint32_t)ch, periph);
    else    gdma_ll_rx_connect_to_periph(LL_GDMA_HW, (uint32_t)ch, periph);
}
static inline void ll_gdma_disconnect(bool tx, int ch)
{
    if (tx) gdma_ll_tx_disconnect_all(LL_GDMA_HW, (uint32_t)ch);
    else    gdma_ll_rx_disconnect_all(LL_GDMA_HW, (uint32_t)ch);
}
static inline void ll_gdma_reset(bool tx, int ch)
{
    if (tx) gdma_ll_tx_reset_channel(LL_GDMA_HW, (uint32_t)ch);
    else    gdma_ll_rx_reset_channel(LL_GDMA_HW, (uint32_t)ch);
}
static inline void ll_gdma_start(bool tx, int ch, uint32_t desc)
{
    if (tx) {
        gdma_ll_tx_set_desc_addr(LL_GDMA_HW, (uint32_t)ch, desc);
        gdma_ll_tx_start(LL_GDMA_HW, (uint32_t)ch);
    } else {
        gdma_ll_rx_set_desc_addr(LL_GDMA_HW, (uint32_t)ch, desc);
        gdma_ll_rx_start(LL_GDMA_HW, (uint32_t)ch);
    }
}
static inline void ll_gdma_stop(bool tx, int ch)
{
    if (tx) gdma_ll_tx_stop(LL_GDMA_HW, (uint32_t)ch);
    else    gdma_ll_rx_stop(LL_GDMA_HW, (uint32_t)ch);
}
static inline void ll_gdma_bursts(bool tx, int ch, bool data, bool descriptors)
{
    if (tx) {
        gdma_ll_tx_enable_data_burst(LL_GDMA_HW, (uint32_t)ch, data);
        gdma_ll_tx_enable_descriptor_burst(LL_GDMA_HW, (uint32_t)ch, descriptors);
    } else {
        gdma_ll_rx_enable_data_burst(LL_GDMA_HW, (uint32_t)ch, data);
        gdma_ll_rx_enable_descriptor_burst(LL_GDMA_HW, (uint32_t)ch, descriptors);
    }
}
/* The interrupt mask is written outside any lock: a channel has one owner. */
static inline void ll_gdma_intr(bool tx, int ch, uint32_t mask, bool on)
{
    if (tx) gdma_ll_tx_enable_interrupt(LL_GDMA_HW, (uint32_t)ch, mask, on);
    else    gdma_ll_rx_enable_interrupt(LL_GDMA_HW, (uint32_t)ch, mask, on);
}
/* Reads and clears. */
static inline uint32_t ll_gdma_intr_take(bool tx, int ch)
{
    uint32_t st;
    if (tx) {
        st = gdma_ll_tx_get_interrupt_status(LL_GDMA_HW, (uint32_t)ch, false);
        gdma_ll_tx_clear_interrupt_status(LL_GDMA_HW, (uint32_t)ch, st);
    } else {
        st = gdma_ll_rx_get_interrupt_status(LL_GDMA_HW, (uint32_t)ch, false);
        gdma_ll_rx_clear_interrupt_status(LL_GDMA_HW, (uint32_t)ch, st);
    }
    return st;
}
/* The descriptor whose end raised the last end-of-frame interrupt. */
static inline uint32_t ll_gdma_eof_desc(bool tx, int ch)
{
    return tx ? gdma_ll_tx_get_eof_desc_addr(LL_GDMA_HW, (uint32_t)ch)
              : gdma_ll_rx_get_success_eof_desc_addr(LL_GDMA_HW, (uint32_t)ch);
}
#endif
