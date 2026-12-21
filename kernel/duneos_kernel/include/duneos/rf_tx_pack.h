#pragma once

/*
 * LIRC mode2 words -> RMT symbols, for the sub-GHz transmit path (ADR 071).
 *
 * Pure C: hal_ir.c's RMT encoder callback calls it from the ISR, and
 * tests/host/test_rf_tx_pack.c runs it on the host. A symbol is the 32-bit
 * RMT word (bits 0-14 duration0, 15 level0, 16-30 duration1, 31 level1), one
 * tick per microsecond. A run longer than the 15-bit field is split into
 * consecutive runs at the same level, never clamped, so the on-air time equals
 * the sum of the durations. The words are read with memcpy: a caller's buffer
 * need not be word-aligned.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define RF_TX_MAX_RUN_US 32767u

typedef struct {
    const uint8_t *bytes;
    size_t         n;
    size_t         idx;
    uint32_t       left;
    unsigned       level;
} rf_tx_pack_t;

void   rf_tx_pack_init(rf_tx_pack_t *p, const void *words, size_t n_words);

/* Packs up to max_syms symbols into syms[]. *done is set once every run has
 * been emitted; an odd run count closes with a zero-duration low half, the
 * RMT end marker. Returns the number of symbols written. */
size_t rf_tx_pack_step(rf_tx_pack_t *p, uint32_t *syms, size_t max_syms, bool *done);

/* Sum of the PULSE and SPACE durations of `n_words` words, in microseconds. */
uint64_t rf_tx_total_us(const void *words, size_t n_words);
