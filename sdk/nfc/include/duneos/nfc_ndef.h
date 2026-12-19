#pragma once

/*
 * nfc_ndef — NFC Forum NDEF: the Type 2 TLV container and the records in it.
 *
 * Pure parser over a caller buffer. It has no way to log: a Wi-Fi record
 * carries a network key, and the only place that key may go is the screen of
 * the app that asked for the parse.
 *
 * Understood: well-known URI (with the prefix table) and Text (language,
 * UTF-8), the Wi-Fi Simple Configuration MIME record (SSID, authentication
 * type, network key), and any other record as its type and payload length.
 * A chunked record is refused with -ENOTSUP; a length that overruns its
 * container is -EBADMSG; nothing is read past the buffer.
 */

#include <stddef.h>
#include <stdint.h>

#include "duneos/nfc_card.h"

#define NFC_NDEF_TEXT_MAX  96
#define NFC_NDEF_TYPE_MAX  32
#define NFC_NDEF_SSID_MAX  32
#define NFC_NDEF_KEY_MAX   64

typedef enum {
    NFC_NDEF_OTHER = 0,
    NFC_NDEF_URI,
    NFC_NDEF_TEXT,
    NFC_NDEF_WIFI,
} nfc_ndef_kind_t;

typedef struct {
    nfc_ndef_kind_t kind;
    char     text[NFC_NDEF_TEXT_MAX];   /* the URI, or the text; cut when longer */
    char     lang[8];                   /* Text */
    char     type[NFC_NDEF_TYPE_MAX];   /* the record type as the format names it */
    uint32_t payload_len;
    char     ssid[NFC_NDEF_SSID_MAX + 1];  /* Wi-Fi */
    char     auth[16];
    char     net_key[NFC_NDEF_KEY_MAX + 1];
} nfc_ndef_rec_t;

/* Walk the TLVs of a Type 2 data area (the bytes from page 4 on) for the
 * NDEF message. Returns 1 with its offset and length, 0 when there is none
 * (a terminator or the end of the area comes first), -EBADMSG when a TLV
 * length overruns the buffer. */
int nfc_ndef_find(const uint8_t *mem, size_t len, size_t *off, size_t *msg_len);

/* Parse a message into at most `max` records. Returns the record count
 * (records past `max` are skipped, not an error), or a negative errno. */
int nfc_ndef_parse(const uint8_t *msg, size_t len, nfc_ndef_rec_t *recs, size_t max);

/* find + parse over the user pages of an Ultralight/NTAG model. 0 with no
 * message or no readable pages. */
int nfc_ndef_from_dev(const nfc_dev_t *d, nfc_ndef_rec_t *recs, size_t max);
