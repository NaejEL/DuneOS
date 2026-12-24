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

/* A write is sent in pieces, so a stop is looked at and progress is marked between two of
 * them (a LIRC word is up to 16.7 s, a frame list of 1024 words up to hours). Returns the
 * number of words of the first piece: the shortest prefix that ends on a SPACE (or on the
 * last word) once its on-air time reaches `budget_us`, so a piece never cuts a mark. At
 * least 1 when n_words > 0. */
size_t rf_tx_piece_words(const void *words, size_t n_words, uint64_t budget_us);

/* True when no PULSE or SPACE word lasts more than `max_us`. */
bool rf_tx_words_within(const void *words, size_t n_words, uint32_t max_us);

typedef struct {
    /* Sends `n` words: 0 or -errno. */
    int  (*send)(void *ctx, const void *words, size_t n);
    /* True when a stop is pending or its grace is over: the frame ends between two pieces. */
    bool (*stopped)(void *ctx);
    /* A piece went out: progress for the kernel section the write runs in. */
    void (*progress)(void *ctx);
    void  *ctx;
} rf_tx_ops_t;

/* Sends `n_words` words piece by piece (rf_tx_piece_words, `budget_us` each). Returns the
 * words sent: fewer than asked when a stop ended it or a later piece failed. A first piece
 * that fails returns its -errno, so the caller reports an error only when nothing went out.
 * The first piece is always sent. */
long rf_tx_send_pieces(const void *words, size_t n_words, uint64_t budget_us,
                       const rf_tx_ops_t *ops);
