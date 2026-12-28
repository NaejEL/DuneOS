#pragma once
/*
 * A chip that is an SDIO card, on an SDMMC controller (duneos/hal_sdmmc.h): its start, its registers and its
 * data. What the registers mean is the caller's. One task at a time. 0 or -errno, the controller's;
 * -EIO also when the card refuses, -EOPNOTSUPP when it is no SDIO card.
 */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define DUNEOS_SDIO_BLOCK 512u

/* What this file sends, for duneos_sdmmc_slot_t.allowed. */
#define DUNEOS_SDIO_COMMANDS (1ull << 0 | 1ull << 3 | 1ull << 5 | 1ull << 7 | 1ull << 52 | 1ull << 53)

typedef struct {
    unsigned slot;
    uint8_t  lines;
    uint32_t khz;       /* obtained */
} duneos_sdio_card_t;

/* The slot is open. `lines` wired, `khz` at most: above 25 MHz only if the card has a high-speed mode. */
int duneos_sdio_card_init(duneos_sdio_card_t *c, unsigned slot, unsigned lines, uint32_t khz);

/* Function `fn` (1 to 7) on, its interrupt let through, its blocks DUNEOS_SDIO_BLOCK long; within `ms`. */
int duneos_sdio_card_enable(duneos_sdio_card_t *c, unsigned fn, uint32_t ms);

int duneos_sdio_card_byte(duneos_sdio_card_t *c, unsigned fn, uint32_t reg, bool write, uint8_t *v);
/* `n` a multiple of the block, or a multiple of 4 below it. */
int duneos_sdio_card_move(duneos_sdio_card_t *c, unsigned fn, uint32_t addr, bool write, void *buf, size_t n);
