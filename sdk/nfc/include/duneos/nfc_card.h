#pragma once

/*
 * nfc_card — the card model of the NFC app, and the rules every card obeys.
 *
 * Pure C17: no fd, no log, no generated header, so each file of sdk/nfc/ that
 * an app lists in `sources:` also compiles on the host. The model holds what
 * Flipper's .nfc format (Version 4) holds, in the size a 4K MIFARE Classic
 * needs and no more; a union keeps an Ultralight and a Classic from paying for
 * each other.
 *
 * Errors follow ADR 001: 0 or a count on success, -errno on failure.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define NFC_UID_MAX       10
#define NFC_ATS_MAX       40
#define NFC_BLOCK_SIZE    16
#define NFC_KEY_LEN       6
#define NFC_UL_PAGES_MAX  231
#define NFC_CLASSIC_BLOCKS_MAX 256
#define NFC_CLASSIC_SECTORS_MAX 40

typedef enum {
    NFC_TYPE_NONE = 0,
    NFC_TYPE_ISO3A,
    NFC_TYPE_ISO4A,
    NFC_TYPE_UL,           /* MIFARE Ultralight or NTAG, before GET_VERSION says which */
    NFC_TYPE_UL11,
    NFC_TYPE_UL21,
    NFC_TYPE_NTAG213,
    NFC_TYPE_NTAG215,
    NFC_TYPE_NTAG216,
    NFC_TYPE_CLASSIC_MINI,
    NFC_TYPE_CLASSIC_1K,
    NFC_TYPE_CLASSIC_4K,
} nfc_type_t;

typedef struct {
    nfc_type_t type;
    uint8_t    uid_len;
    uint8_t    uid[NFC_UID_MAX];
    uint16_t   atqa;           /* first byte on the file and on the air is the MSB */
    uint8_t    sak;
    uint8_t    ats_len;
    uint8_t    ats[NFC_ATS_MAX];
    uint8_t    has_version;
    uint8_t    has_sig;
    union {
        struct {
            uint16_t known[NFC_CLASSIC_BLOCKS_MAX]; /* bit i: byte i of the block is known */
            uint8_t  data[NFC_CLASSIC_BLOCKS_MAX * NFC_BLOCK_SIZE];
        } cl;
        struct {
            uint16_t pages_total;
            uint16_t pages_read;
            uint8_t  version[8];
            uint8_t  sig[32];
            uint32_t counter[3];
            uint8_t  tearing[3];
            uint8_t  failed_auth;
            uint8_t  data[NFC_UL_PAGES_MAX * 4];
        } ul;
    } u;
} nfc_dev_t;

/* ----- type identification -------------------------------------------------- */

/* From ATQA and SAK alone: bit 0x20 of the SAK is ISO14443-4, 0x08/0x18/0x09
 * are MIFARE Classic 1K/4K/Mini, SAK 0 with ATQA 0x0044 is the Ultralight/NTAG
 * family (NFC_TYPE_UL, pending GET_VERSION), anything else ISO14443-3A. */
nfc_type_t nfc_card_identify(uint16_t atqa, uint8_t sak);

/* From the 8 bytes GET_VERSION answers. NULL means the card NAKed it: a plain
 * Ultralight (or a UL C, which the caller tells apart) — NFC_TYPE_UL. A
 * version that names no known Ultralight or NTAG gives NFC_TYPE_NONE. */
nfc_type_t nfc_card_from_version(const uint8_t *ver8);

const char *nfc_type_name(nfc_type_t t);       /* Flipper's `Device type:` text */
nfc_type_t  nfc_type_from_name(const char *s); /* NFC_TYPE_NONE when unknown    */

bool nfc_type_is_classic(nfc_type_t t);
bool nfc_type_is_ul(nfc_type_t t);

/* Pages of an Ultralight/NTAG type, 0 for any other. */
uint16_t nfc_ul_pages_total(nfc_type_t t);

/* NTAG21x and Ultralight EV1 have a password; its page is pages_total - 2. */
bool nfc_ul_has_pwd(nfc_type_t t);

/* ----- MIFARE Classic geometry ---------------------------------------------- */

int nfc_classic_blocks(nfc_type_t t);   /* 20, 64, 256, else 0 */
int nfc_classic_sectors(nfc_type_t t);  /* 5, 16, 40, else 0   */
const char *nfc_classic_size_name(nfc_type_t t); /* "Mini" "1K" "4K" */
nfc_type_t  nfc_classic_from_size_name(const char *s);

int nfc_classic_sector_of(int block);
int nfc_classic_first_block(int sector);
int nfc_classic_sector_blocks(int sector);
int nfc_classic_trailer_block(int sector);
bool nfc_classic_is_trailer(int block);

/* ----- write-safety validators ---------------------------------------------- */

/* Block 0 of a 4-byte UID card ends its UID with the XOR of the four bytes; a
 * 7-byte UID has no BCC to check and only the cascade tag is refused. */
bool nfc_block0_valid(const uint8_t *block0, uint8_t uid_len);

/* Access bits of a sector trailer: C1..C3 of each of the four blocks, each
 * stored once true and once inverted. False when a copy disagrees. */
bool nfc_trailer_access_valid(const uint8_t *trailer16);

/* Key B is readable (by key A) under the access bits 000, 010 and 001. */
bool nfc_trailer_keyb_readable(const uint8_t *trailer16);

/* ----- model helpers --------------------------------------------------------- */

void nfc_dev_init(nfc_dev_t *d, nfc_type_t t);

/* Mark all 16 bytes of a Classic block known and store them. */
void nfc_classic_set_block(nfc_dev_t *d, int block, const uint8_t *data16);
bool nfc_classic_block_known(const nfc_dev_t *d, int block);
bool nfc_classic_byte_known(const nfc_dev_t *d, int block, int byte);
