/*
 * nfc_card — see <duneos/nfc_card.h>.
 *
 * References: NXP MF1S50yyX (MIFARE Classic 1K, memory and access bits),
 * NXP NTAG213/215/216 and MF0ULx1 data sheets (GET_VERSION).
 */

#include "duneos/nfc_card.h"

#include <string.h>
#include <strings.h>

#define ATQA_UL 0x0044u

typedef struct {
    nfc_type_t  type;
    const char *name;
    uint16_t    pages;
} type_row_t;

static const type_row_t TYPES[] = {
    { NFC_TYPE_ISO3A,        "ISO14443-3A",          0   },
    { NFC_TYPE_ISO4A,        "ISO14443-4A",          0   },
    { NFC_TYPE_UL,           "Mifare Ultralight",    16  },
    { NFC_TYPE_UL11,         "Mifare Ultralight 11", 20  },
    { NFC_TYPE_UL21,         "Mifare Ultralight 21", 41  },
    { NFC_TYPE_NTAG213,      "NTAG213",              45  },
    { NFC_TYPE_NTAG215,      "NTAG215",              135 },
    { NFC_TYPE_NTAG216,      "NTAG216",              231 },
    { NFC_TYPE_CLASSIC_MINI, "Mifare Classic",       0   },
    { NFC_TYPE_CLASSIC_1K,   "Mifare Classic",       0   },
    { NFC_TYPE_CLASSIC_4K,   "Mifare Classic",       0   },
};
#define TYPE_COUNT (sizeof(TYPES) / sizeof(TYPES[0]))

nfc_type_t nfc_card_identify(uint16_t atqa, uint8_t sak)
{
    if (sak & 0x20) return NFC_TYPE_ISO4A;
    switch (sak & 0x7F) {
    case 0x08: return NFC_TYPE_CLASSIC_1K;
    case 0x18: return NFC_TYPE_CLASSIC_4K;
    case 0x09: return NFC_TYPE_CLASSIC_MINI;
    case 0x00: return atqa == ATQA_UL ? NFC_TYPE_UL : NFC_TYPE_ISO3A;
    default:   return NFC_TYPE_ISO3A;
    }
}

nfc_type_t nfc_card_from_version(const uint8_t *v)
{
    if (!v) return NFC_TYPE_UL;
    if (v[0] != 0x00 || v[1] != 0x04) return NFC_TYPE_NONE;
    if (v[2] == 0x04) {
        switch (v[6]) {
        case 0x0F: return NFC_TYPE_NTAG213;
        case 0x11: return NFC_TYPE_NTAG215;
        case 0x13: return NFC_TYPE_NTAG216;
        default:   return NFC_TYPE_NONE;
        }
    }
    if (v[2] == 0x03) {
        switch (v[6]) {
        case 0x0B: return NFC_TYPE_UL11;
        case 0x0E: return NFC_TYPE_UL21;
        default:   return NFC_TYPE_NONE;
        }
    }
    return NFC_TYPE_NONE;
}

const char *nfc_type_name(nfc_type_t t)
{
    for (size_t i = 0; i < TYPE_COUNT; i++)
        if (TYPES[i].type == t) return TYPES[i].name;
    return "Unknown";
}

nfc_type_t nfc_type_from_name(const char *s)
{
    if (!s) return NFC_TYPE_NONE;
    if (strcmp(s, "NTAG/Ultralight") == 0) return NFC_TYPE_UL;
    for (size_t i = 0; i < TYPE_COUNT; i++) {
        if (strcmp(TYPES[i].name, s) != 0) continue;
        return TYPES[i].type == NFC_TYPE_CLASSIC_MINI
                   || TYPES[i].type == NFC_TYPE_CLASSIC_4K
                   ? NFC_TYPE_CLASSIC_1K : TYPES[i].type;
    }
    return NFC_TYPE_NONE;
}

bool nfc_type_is_classic(nfc_type_t t)
{
    return t == NFC_TYPE_CLASSIC_MINI || t == NFC_TYPE_CLASSIC_1K
        || t == NFC_TYPE_CLASSIC_4K;
}

bool nfc_type_is_ul(nfc_type_t t)
{
    return t >= NFC_TYPE_UL && t <= NFC_TYPE_NTAG216;
}

uint16_t nfc_ul_pages_total(nfc_type_t t)
{
    if (!nfc_type_is_ul(t)) return 0;
    for (size_t i = 0; i < TYPE_COUNT; i++)
        if (TYPES[i].type == t) return TYPES[i].pages;
    return 0;
}

bool nfc_ul_has_pwd(nfc_type_t t)
{
    return t == NFC_TYPE_UL11 || t == NFC_TYPE_UL21 || t == NFC_TYPE_NTAG213
        || t == NFC_TYPE_NTAG215 || t == NFC_TYPE_NTAG216;
}

/* ----- Classic geometry ----------------------------------------------------- */

int nfc_classic_blocks(nfc_type_t t)
{
    switch (t) {
    case NFC_TYPE_CLASSIC_MINI: return 20;
    case NFC_TYPE_CLASSIC_1K:   return 64;
    case NFC_TYPE_CLASSIC_4K:   return 256;
    default:                    return 0;
    }
}

int nfc_classic_sectors(nfc_type_t t)
{
    switch (t) {
    case NFC_TYPE_CLASSIC_MINI: return 5;
    case NFC_TYPE_CLASSIC_1K:   return 16;
    case NFC_TYPE_CLASSIC_4K:   return 40;
    default:                    return 0;
    }
}

const char *nfc_classic_size_name(nfc_type_t t)
{
    switch (t) {
    case NFC_TYPE_CLASSIC_MINI: return "Mini";
    case NFC_TYPE_CLASSIC_1K:   return "1K";
    case NFC_TYPE_CLASSIC_4K:   return "4K";
    default:                    return "";
    }
}

nfc_type_t nfc_classic_from_size_name(const char *s)
{
    if (!s) return NFC_TYPE_NONE;
    if (strcasecmp(s, "Mini") == 0) return NFC_TYPE_CLASSIC_MINI;
    if (strcasecmp(s, "1K") == 0)   return NFC_TYPE_CLASSIC_1K;
    if (strcasecmp(s, "4K") == 0)   return NFC_TYPE_CLASSIC_4K;
    return NFC_TYPE_NONE;
}

int nfc_classic_sector_of(int block)
{
    if (block < 0) return -1;
    return block < 128 ? block / 4 : 32 + (block - 128) / 16;
}

int nfc_classic_first_block(int sector)
{
    if (sector < 0) return -1;
    return sector < 32 ? sector * 4 : 128 + (sector - 32) * 16;
}

int nfc_classic_sector_blocks(int sector)
{
    return sector < 32 ? 4 : 16;
}

int nfc_classic_trailer_block(int sector)
{
    return nfc_classic_first_block(sector) + nfc_classic_sector_blocks(sector) - 1;
}

bool nfc_classic_is_trailer(int block)
{
    int s = nfc_classic_sector_of(block);
    return s >= 0 && block == nfc_classic_trailer_block(s);
}

/* ----- validators ------------------------------------------------------------ */

bool nfc_block0_valid(const uint8_t *b, uint8_t uid_len)
{
    if (!b) return false;
    if (uid_len == 4)
        return b[4] == (uint8_t)(b[0] ^ b[1] ^ b[2] ^ b[3]);
    if (uid_len == 7) return b[0] != 0x88;
    return false;
}

bool nfc_trailer_access_valid(const uint8_t *t)
{
    if (!t) return false;
    uint8_t c1 = t[7] >> 4, c2 = t[8] & 0x0F, c3 = t[8] >> 4;
    uint8_t n1 = t[6] & 0x0F, n2 = t[6] >> 4, n3 = t[7] & 0x0F;
    return n1 == (uint8_t)(~c1 & 0x0F) && n2 == (uint8_t)(~c2 & 0x0F)
        && n3 == (uint8_t)(~c3 & 0x0F);
}

bool nfc_trailer_keyb_readable(const uint8_t *t)
{
    uint8_t c1 = (t[7] >> 7) & 1, c2 = (t[8] >> 3) & 1, c3 = (t[8] >> 7) & 1;
    return (c1 == 0 && c2 == 0 && c3 == 0)
        || (c1 == 0 && c2 == 1 && c3 == 0)
        || (c1 == 0 && c2 == 0 && c3 == 1);
}

/* ----- model ----------------------------------------------------------------- */

void nfc_dev_init(nfc_dev_t *d, nfc_type_t t)
{
    memset(d, 0, sizeof(*d));
    d->type = t;
    if (nfc_type_is_ul(t)) d->u.ul.pages_total = nfc_ul_pages_total(t);
}

void nfc_classic_set_block(nfc_dev_t *d, int block, const uint8_t *data16)
{
    if (block < 0 || block >= NFC_CLASSIC_BLOCKS_MAX) return;
    memcpy(d->u.cl.data + (size_t)block * NFC_BLOCK_SIZE, data16, NFC_BLOCK_SIZE);
    d->u.cl.known[block] = 0xFFFF;
}

bool nfc_classic_block_known(const nfc_dev_t *d, int block)
{
    return block >= 0 && block < NFC_CLASSIC_BLOCKS_MAX
        && d->u.cl.known[block] == 0xFFFF;
}

bool nfc_classic_byte_known(const nfc_dev_t *d, int block, int byte)
{
    return block >= 0 && block < NFC_CLASSIC_BLOCKS_MAX && byte >= 0
        && byte < NFC_BLOCK_SIZE && (d->u.cl.known[block] >> byte) & 1;
}
