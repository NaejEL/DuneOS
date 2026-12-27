#pragma once

/*
 * An SD card in SPI mode: one command of sd_card.h put on the wire, with its CRC7, its data
 * blocks, their tokens and their CRC16. Free of any chip: the bytes leave through a
 * duneos_sd_spi_io_t.
 *
 * Every wait is bounded, and sleeps once it has lasted long enough to be worth a task switch: a
 * card may be busy for 250 ms and more. A command that did not end well leaves the card in an
 * unknown place (inside a block, or still storing one). The next command first brings it back,
 * without a reset: it clocks out what is left of the block, which the card then rejects by its
 * CRC16, stops a multi-block transfer, and waits for the card to be ready, all within the same
 * bound. The card and its file system stay usable, and nothing half-written is stored.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "duneos/sd_card.h"

/* The card's busy time, each block. */
#define DUNEOS_SD_SPI_WAIT_MS   2000u
/* The whole of one command, the recovery of the one before included. */
#define DUNEOS_SD_SPI_TOTAL_MS  4000u

typedef struct {
    void *ctx;
    /* Full duplex, the chip select as it is. rx may be NULL, or tx itself. 0 or -errno. */
    int      (*xfer)(void *ctx, const uint8_t *tx, uint8_t *rx, size_t n);
    void     (*select)(void *ctx, bool on);
    uint32_t (*now_us)(void *ctx);
    void     (*sleep_ms)(void *ctx, uint32_t ms);
} duneos_sd_spi_io_t;

typedef struct {
    const duneos_sd_spi_io_t *io;
    uint8_t  cut;        /* what the last command left unfinished */
    uint8_t  wrote;      /* the kind of write the last command was */
    bool     crc_on;     /* CMD59: the card checks what it receives, and so do we */
    bool     stuck;      /* the last wait for the card ran out: the next ones are short */
    uint16_t access_us;  /* what the card takes, lately: to find a sector */
    uint16_t stop_us;    /* to end a multi-block read */
    uint16_t store_us;   /* to store the last block of a write */
    uint16_t held;       /* the status a recovery read, for the next CMD13 */
    uint32_t t0_us;
    uint32_t recoveries;
} duneos_sd_spi_t;

void duneos_sd_spi_init(duneos_sd_spi_t *s, const duneos_sd_spi_io_t *io);

/* The caller holds the bus. The chip select is high, and the card off the line, at the return. */
int duneos_sd_spi_command(duneos_sd_spi_t *s, duneos_sd_cmd_t *cmd);

uint8_t  duneos_sd_crc7 (const uint8_t *p, size_t n);
uint16_t duneos_sd_crc16(const uint8_t *p, size_t n);
