#pragma once

/*
 * SD-WAKE-01: bring back an SPI-mode SD card that a reset left in the middle of a
 * data block. Pure C: the bytes leave through the caller's sd_wake_io_t, so the
 * sequence runs against a fake card on the host.
 *
 * Error convention (ADR 001): 0 when the card answered CMD0 with R1 idle, -ENODEV
 * when MISO never left 0xFF (no card), -EBUSY when the line stayed busy (0x00) for
 * the whole busy budget, so no CMD0 was sent into it, -EIO when something answered
 * and the card never went idle, -ETIMEDOUT when the byte budget ran out, or the
 * transport's own -errno.
 *
 * Limits. The 0xFF filler that completes a cut write block is rejected by the
 * card's CRC16 (the mount sets CMD59 on, sdmmc_card_init), so the old sector stays;
 * with CRC off the card would store the filler. As a last resort only (the line
 * stayed 0xFF and CMD0 got no answer) a card that answered CMD24 and waits for its
 * token is given a start token and a block it rejects the same way; with CRC off
 * that block would be written to the sector. CMD12 is sent
 * once, whatever the line says, because a multi-block read over zero sectors looks
 * like busy; a card in programming ignores it.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* 1.2 s at the 400 kHz init clock (20 us a byte); the busy budget below is 1.02 s of it. */
#define SD_WAKE_MAX_BYTES  60000u
#define SD_WAKE_BUSY_CHUNK 64u
#define SD_WAKE_BUSY_CHUNKS 800u

typedef struct {
    void *ctx;
    /* n bytes of 0xFF clocked with CS high; MISO is not read. */
    int (*clocks_cs_high)(void *ctx, size_t n);
    /* One CS-low transaction of n bytes. Byte i leaves as tx[i] while i < tx_len and
     * as 0xFF after; rx may be NULL. */
    int (*xfer)(void *ctx, const uint8_t *tx, size_t tx_len, uint8_t *rx, size_t n);
} sd_wake_io_t;

typedef struct {
    uint32_t bytes;     /* clocked in all, CS high and low */
    bool     full;      /* the drain/CMD12/stop-token path ran */
    bool     heard;     /* MISO left 0xFF at least once */
    bool     nonzero;   /* a byte other than 0x00 was read: a held-low line never shows one */
} sd_wake_result_t;

/* Whether the mount goes on to the bring-up after a run that said rc. Only a busy line is
 * ever refused. A line that read nothing but 0x00 on a power-on boot is not a busy card:
 * a card powered a moment ago does not drive its data-out before the first CMD0, so an
 * undriven line may read low. The EN pin reports the same reset with the card still
 * powered; only a line at 0x00 for over 1 s then gets this CMD0. Anywhere else
 * (a warm boot, a remount) the card may be programming and no command is sent. */
bool sd_wake_mount_may_proceed(int rc, const sd_wake_result_t *r, bool power_on_boot);

/* force_full skips the two-CMD0 fast path (used after a failed mount). */
int sd_wake_run(const sd_wake_io_t *io, bool force_full, sd_wake_result_t *out);
