#pragma once
#include "hal/spi_ll.h"
typedef struct { int unused; } gdma_dev_t;
extern spi_dev_t hw;
static gdma_dev_t fake_gdma;
static uint32_t fake_tx_addr, fake_rx_addr;
#define GDMA_LL_GET_HW(i) (&fake_gdma)
static inline void gdma_ll_rx_reset_channel(gdma_dev_t *g, uint32_t c) { (void)g; if (c != 3) fake_viol("receive channel"); hw.rx_desc = NULL; }
static inline void gdma_ll_tx_reset_channel(gdma_dev_t *g, uint32_t c) { (void)g; if (c != 2) fake_viol("transmit channel"); hw.tx_desc = NULL; }
static inline void gdma_ll_rx_set_desc_addr(gdma_dev_t *g, uint32_t c, uint32_t a) { (void)g; (void)c; fake_rx_addr = a; }
static inline void gdma_ll_tx_set_desc_addr(gdma_dev_t *g, uint32_t c, uint32_t a) { (void)g; (void)c; fake_tx_addr = a; }
static inline void gdma_ll_rx_start(gdma_dev_t *g, uint32_t c) { (void)g; (void)c; hw.rx_desc = fake_desc_at(fake_rx_addr); }
static inline void gdma_ll_tx_start(gdma_dev_t *g, uint32_t c) { (void)g; (void)c; hw.tx_desc = fake_desc_at(fake_tx_addr); }
