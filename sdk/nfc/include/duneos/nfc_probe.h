#pragma once

/*
 * nfc_probe — the headless self-check of the PN532, for a board run with no
 * one at the screen (`run nfc probe`).
 *
 * It wakes the chip, reads its firmware version, then waits up to two seconds
 * for a card. Two kinds of line go to `say`, one call each, no newline:
 *   "PN532 IC 0x32 firmware 1.6 support 0x07"      or "PN532 no answer (-5)"
 *   "card: Mifare Classic uid_len 4"            only when a card answered
 * The UID itself is never printed: the line ends up in a shell log.
 *
 * Returns 0 when the chip answered (with or without a card), -errno when it
 * did not. The chip is left released and the bus idle.
 */

#include "duneos/pn532.h"

#define NFC_PROBE_WAIT_MS   2000u
#define NFC_PROBE_SLICE_MS  100u
#define NFC_PROBE_LINE_MAX  64

typedef void (*nfc_probe_say_t)(void *ctx, const char *line);

int nfc_probe(pn532_t *nfc, nfc_probe_say_t say, void *ctx);
