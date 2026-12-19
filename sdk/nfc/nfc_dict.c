/*
 * nfc_dict — see <duneos/nfc_dict.h>.
 */

#include "duneos/nfc_dict.h"

#include <errno.h>
#include <string.h>

/* Public defaults only: the transport key, the MAD and NFC Forum keys, the
 * NXP application-note keys and the ones libnfc's own tools try first. */
const uint8_t nfc_dict_defaults[NFC_DICT_DEFAULT_COUNT][NFC_KEY_LEN] = {
    { 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF },
    { 0xA0, 0xA1, 0xA2, 0xA3, 0xA4, 0xA5 },
    { 0xD3, 0xF7, 0xD3, 0xF7, 0xD3, 0xF7 },
    { 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 },
    { 0xB0, 0xB1, 0xB2, 0xB3, 0xB4, 0xB5 },
    { 0x4D, 0x3A, 0x99, 0xC3, 0x51, 0xDD },
    { 0x1A, 0x98, 0x2C, 0x7E, 0x45, 0x9A },
    { 0xAA, 0xBB, 0xCC, 0xDD, 0xEE, 0xFF },
    { 0x71, 0x4C, 0x5C, 0x88, 0x6E, 0x97 },
    { 0x58, 0x7E, 0xE5, 0xF9, 0x35, 0x0F },
    { 0xA0, 0x47, 0x8C, 0xC3, 0x90, 0x91 },
    { 0x53, 0x3C, 0xB6, 0xC7, 0x23, 0xF6 },
    { 0x8F, 0xD0, 0xA4, 0xF2, 0x56, 0xE9 },
};

static int hex_val(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

int nfc_dict_line(const char *line, size_t n, uint8_t key[NFC_KEY_LEN])
{
    while (n && (line[n - 1] == '\r' || line[n - 1] == ' ' || line[n - 1] == '\t')) n--;
    while (n && (*line == ' ' || *line == '\t')) { line++; n--; }
    if (n == 0 || line[0] == '#') return 0;
    if (n != 2 * NFC_KEY_LEN) return -EINVAL;
    for (size_t i = 0; i < NFC_KEY_LEN; i++) {
        int hi = hex_val(line[2 * i]), lo = hex_val(line[2 * i + 1]);
        if (hi < 0 || lo < 0) return -EINVAL;
        key[i] = (uint8_t)(hi << 4 | lo);
    }
    return 1;
}

int nfc_dict_parse(const char *buf, size_t n, uint8_t (*keys)[NFC_KEY_LEN],
                   size_t cap, unsigned *rejected)
{
    size_t count = 0;
    unsigned bad = 0;
    size_t pos = 0;
    while (pos < n) {
        size_t end = pos;
        while (end < n && buf[end] != '\n') end++;
        uint8_t k[NFC_KEY_LEN];
        int rc = nfc_dict_line(buf + pos, end - pos, k);
        if (rc < 0) {
            bad++;
        } else if (rc > 0) {
            bool dup = false;
            for (size_t i = 0; i < count && !dup; i++)
                dup = memcmp(keys[i], k, NFC_KEY_LEN) == 0;
            if (!dup && count < cap) memcpy(keys[count++], k, NFC_KEY_LEN);
        }
        pos = end + 1;
    }
    if (rejected) *rejected = bad;
    return (int)count;
}
