#pragma once

/*
 * nfc_dict — the MIFARE Classic key dictionary, in Flipper's text format.
 *
 * One 12-hex-digit key per line, `#` comments, blank lines, CRLF and either
 * case accepted. A line that is none of these is rejected, counted, and
 * skipped. The built-in list holds only keys that NXP, the NFC Forum and the
 * MIFARE application directory publish; a larger dictionary is the user's own
 * file, read line by line from the card, never loaded whole.
 */

#include <stddef.h>
#include <stdint.h>

#include "duneos/nfc_card.h"

#define NFC_DICT_DEFAULT_COUNT 13

extern const uint8_t nfc_dict_defaults[NFC_DICT_DEFAULT_COUNT][NFC_KEY_LEN];

/* One line, without its newline. Returns 1 with `key` filled, 0 for a blank
 * or comment line, -EINVAL for a line that is neither. */
int nfc_dict_line(const char *line, size_t n, uint8_t key[NFC_KEY_LEN]);

/* A whole buffer: stores the valid keys in file order, duplicates dropped,
 * up to `cap`, and counts the rejected lines. Returns the number stored. */
int nfc_dict_parse(const char *buf, size_t n, uint8_t (*keys)[NFC_KEY_LEN],
                   size_t cap, unsigned *rejected);
