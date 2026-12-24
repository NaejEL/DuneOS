#pragma once

/*
 * SD-WAKE-01: bring back an SPI-mode SD card that a reset left in the middle of a
 * data block. Pure C: the bytes leave through the caller's sd_wake_io_t, so the
 * sequence runs against a fake card on the host.
 *
 * Error convention (ADR 001): 0 when the card answered CMD0 with R1 idle, -ENODEV
 * when MISO never left 0xFF (no card), -EIO when something answered and the card
 * never went idle, -ETIMEDOUT when the byte budget ran out, or the transport's
 * own -errno.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* 0.8 s at the 400 kHz init clock (20 us a byte). */
#define SD_WAKE_MAX_BYTES 40000u

typedef struct {
    void *ctx;
    /* n bytes of 0xFF clocked with CS high; MISO is not read. */
    int (*clocks_cs_high)(void *ctx, size_t n);
    /* One CS-low transaction of n bytes. tx NULL clocks 0xFF; rx may be NULL. */
    int (*xfer)(void *ctx, const uint8_t *tx, uint8_t *rx, size_t n);
} sd_wake_io_t;

typedef struct {
    uint32_t bytes;     /* clocked in all, CS high and low */
    bool     full;      /* the drain/CMD12/stop-token path ran */
    bool     heard;     /* MISO left 0xFF at least once */
} sd_wake_result_t;

/* force_full skips the two-CMD0 fast path (used after a failed mount). */
int sd_wake_run(const sd_wake_io_t *io, bool force_full, sd_wake_result_t *out);
