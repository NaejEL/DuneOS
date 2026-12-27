#pragma once
/* The DMA channels, as the model of test_hal_ll_i2s.c runs them. */
#include <stdbool.h>
#include <stdint.h>
#define LL_GDMA_TX_IRQ0 100
#define LL_GDMA_RX_IRQ0 110
#define GDMA_LL_EVENT_TX_EOF     2u
#define GDMA_LL_EVENT_RX_SUC_EOF 2u
#define SOC_GDMA_TRIG_PERIPH_I2S0 3
int      ll_gdma_take(bool tx);
void     ll_gdma_give(bool tx, int ch);
void     ll_gdma_connect(bool tx, int ch, int periph);
void     ll_gdma_reset(bool tx, int ch);
void     ll_gdma_start(bool tx, int ch, uint32_t desc);
void     ll_gdma_stop(bool tx, int ch);
void     ll_gdma_intr(bool tx, int ch, uint32_t mask, bool on);
uint32_t ll_gdma_intr_take(bool tx, int ch);
uint32_t ll_gdma_eof_desc(bool tx, int ch);
