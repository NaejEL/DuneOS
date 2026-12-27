#pragma once

/*
 * The SD memory card protocol, free of any chip and any bus: identification, the CSD and CID,
 * reading, writing, erasing and what to do when one of them fails. The commands leave through a
 * duneos_sd_host_t: sd_spi.c for a card in SPI mode, sd_native.c for one on an SDMMC
 * controller. tests/host/test_sd_card.c and test_sd_native.c run them against simulated cards.
 *
 * 0 or -errno (ADR 001). -ENODEV: nobody answers, or the card lost its initialisation (pulled out,
 * powered off); -ETIMEDOUT: it stayed busy or silent; -EILSEQ: a CRC did not match; -EIO: the card
 * refused, `last` says why; -EOPNOTSUPP: the card does not know the command.
 *
 * After a failed write each sector of the range holds its old or its new content, never a mix: a
 * block the card did not receive whole fails its CRC16 and is not stored. A write or a read that
 * fails is tried again while that can help, so an error that comes out is one the card kept
 * giving. The file system on the card is then as after a power cut between two sector writes.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define DUNEOS_SD_SECTOR      512u
/* Sectors in one command: the bus and the card are given back between two. */
#define DUNEOS_SD_CHUNK       64u

typedef enum {
    DUNEOS_SD_R1,
    DUNEOS_SD_R1B,      /* R1, then busy */
    DUNEOS_SD_R2,       /* the two status bytes of CMD13; value holds the second one */
    DUNEOS_SD_R3,       /* R3 or R7: R1 and a word */
    DUNEOS_SD_R6,       /* native: CMD3, the card's address in the upper half of value */
    DUNEOS_SD_R0,       /* native: CMD0 has no answer */
} duneos_sd_rsp_t;

typedef struct {
    uint8_t   index;
    uint8_t   rsp;
    bool      write;
    uint8_t   r1;        /* out */
    uint32_t  arg;
    uint32_t  value;     /* out */
    uint8_t  *data;      /* blocks * blklen bytes, read or written */
    uint32_t  blocks;
    uint16_t  blklen;
    uint32_t  done;      /* out: blocks moved whole and checked */
} duneos_sd_cmd_t;

typedef struct {
    void *ctx;
    /* Around one operation: a few commands that must not be mixed with another task's. */
    int      (*begin)(void *ctx);
    void     (*end)(void *ctx);
    /* One command and its data. 0 when the card answered it with no error bit in R1. */
    int      (*command)(void *ctx, duneos_sd_cmd_t *cmd);
    /* The rate obtained, at most khz, or -errno. */
    int      (*set_khz)(void *ctx, uint32_t khz);
    uint32_t (*now_ms)(void *ctx);
    void     (*sleep_ms)(void *ctx, uint32_t ms);
    /* A card in SD mode, with an address: what identifies it differs, and it may have 4 data lines.
     * NULL: SPI mode. The rest of the interface is the same, SPI's R1 and status bits included. */
    int      (*set_lines)(void *ctx, unsigned lines);
    uint8_t  lines;              /* wired: 1 or 4 */
} duneos_sd_host_t;

typedef struct {
    uint8_t  cmd;
    int      err;
    uint16_t status;     /* the card's answer to CMD13 after it: R1 low, the second byte high */
    uint32_t arg;
} duneos_sd_failure_t;

typedef struct {
    const duneos_sd_host_t *host;
    uint64_t sectors;
    uint32_t khz;
    uint32_t erase_unit; /* sectors; an erase covers whole units */
    bool     high_capacity;
    uint8_t  lines;              /* in use */
    uint32_t rca;                /* the card's address, in the upper half; 0 in SPI mode */
    uint8_t  csd[16];
    char     name[6];    /* the CID's product name */
    uint32_t retries;    /* commands sent again since the initialisation */
    duneos_sd_failure_t last;
} duneos_sd_card_t;

/* Identifies the card and sets the bus to the fastest rate both sides take, max_khz at most. */
int duneos_sd_card_init(duneos_sd_card_t *c, const duneos_sd_host_t *host, uint32_t max_khz);

int duneos_sd_card_read (duneos_sd_card_t *c, void *buf, uint64_t lba, uint32_t count);
int duneos_sd_card_write(duneos_sd_card_t *c, const void *buf, uint64_t lba, uint32_t count);

/* The content of the range is gone for good. -EINVAL when it is not made of whole erase units:
 * the card would round it and erase what was not asked for. */
int duneos_sd_card_erase(duneos_sd_card_t *c, uint64_t lba, uint64_t count);

/* 0 when the card answers, with its status in *status (may be NULL). */
int duneos_sd_card_status(duneos_sd_card_t *c, uint16_t *status);

/* The size in the CSD, byte 0 being CSD[127:120]. */
int duneos_sd_csd_sectors(const uint8_t csd[16], uint64_t *sectors);
