#pragma once
/*
 * A memory card in SD mode on an SDMMC controller (duneos/hal_sdmmc.h), as the duneos_sd_host_t that
 * sd_card.c speaks through. The controller is taken for one command at a time: a card that stores, up to a
 * quarter of a second, is asked for its status now and then and holds nobody back.
 */
#include "duneos/sd_card.h"

#define DUNEOS_SD_NATIVE_XFER_MS 1000u      /* one command and its data, blocks stored in the middle included */
#define DUNEOS_SD_NATIVE_PARTS_MS 1500u     /* past it, no other part of a transfer cut in several begins */
#define DUNEOS_SD_NATIVE_BUSY_MS 1000u      /* storing, after it: the specification says 250, 500 for an SDXC */

typedef struct {
    duneos_sd_host_t host;                  /* give &s->host to duneos_sd_card_init() */
    unsigned slot;
    bool     app;                           /* the last command was CMD55 */
    bool     by_sector;                     /* addresses count sectors: a high-capacity card */
    uint32_t rca;                           /* the card's address, from CMD3 */
    uint32_t seen;                          /* error bits an answer brought, and so cleared: CMD13 repeats them */
    /* Around one operation of the card, from its owner; may be NULL. */
    int    (*begin)(void *ctx);
    void   (*end)(void *ctx);
    void    *ctx;
} duneos_sd_native_t;

/* The slot is open (duneos_hal_sdmmc_open), with `lines` wired. */
void duneos_sd_native_init(duneos_sd_native_t *s, unsigned slot, unsigned lines);

/* The commands sd_card.c sends, for duneos_sdmmc_slot_t.allowed: all of them, and those that can change
 * nothing on the card. */
#define DUNEOS_SD_READ_COMMANDS                                                                                 \
    (1ull << 0 | 1ull << 2 | 1ull << 3 | 1ull << 6 | 1ull << 7 | 1ull << 8 | 1ull << 9 | 1ull << 12 | 1ull << 13 | \
     1ull << 16 | 1ull << 17 | 1ull << 18 | 1ull << 41 | 1ull << 51 | 1ull << 55)
#define DUNEOS_SD_ALL_COMMANDS                                                                                  \
    (DUNEOS_SD_READ_COMMANDS | 1ull << 24 | 1ull << 25 | 1ull << 32 | 1ull << 33 | 1ull << 38)
