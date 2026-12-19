#pragma once

/*
 * nfc_write — clone a saved MIFARE Classic dump onto a magic card.
 *
 * Two kinds of card take a rewritten block 0 (the UID and its BCC):
 *   Gen1a  answers a backdoor, a 7-bit 0x40 then 0x43, and then takes MIFARE
 *          WRITE of any block without authentication, trailers included;
 *   Gen2   (CUID) takes an ordinary authenticated WRITE of block 0.
 * The caller says which one it holds: a Gen2 card cannot be told from a plain
 * card without writing it, so this library never guesses.
 *
 * Nothing reaches the bus until the whole dump has been checked: every block
 * known to the byte (no `??`), a valid block 0 (BCC) and valid access bits in
 * every trailer, the two ways a bad dump bricks a card or a sector for good.
 * The only code that raises pn532_t.tag_write_ok is in nfc_write.c, and it
 * lowers it again on every exit; the read path never touches it.
 *
 * Both calls are synchronous. `cancel`, when set, stops before the next block
 * (-ECANCELED, the card left half written); `progress` is called after each
 * block. A target is a type A card as pn532_list_poll() returned it.
 *
 * Errors: -EINVAL for a dump or target that must not be written (nothing was
 * sent), -ENOTSUP when the card has no Gen1a backdoor (nothing written),
 * -EACCES when no key opens a Gen2 sector, -EIO when the card refused a write.
 */

#include "duneos/nfc_card.h"
#include "duneos/pn532.h"

typedef struct {
    void (*progress)(void *ctx, unsigned done, unsigned total);
    void  *ctx;
    const volatile int *cancel;
} nfc_write_cfg_t;

/* The validators alone: 0, or -EINVAL naming nothing but "do not write this". */
int nfc_write_check(const nfc_dev_t *src);

int nfc_write_gen1a(pn532_t *nfc, const nfc_dev_t *src, const pn532_target_t *tgt,
                    const nfc_write_cfg_t *cfg);

int nfc_write_gen2(pn532_t *nfc, const nfc_dev_t *src, const pn532_target_t *tgt,
                   const nfc_write_cfg_t *cfg);
