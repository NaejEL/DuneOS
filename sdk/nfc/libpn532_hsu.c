/*
 * libpn532_hsu — see <duneos/pn532_hsu.h>.
 *
 * Reference: NXP UM0701-02, PN532 User Manual.
 */

#include "duneos/pn532_hsu.h"

#include <errno.h>
#include <string.h>

/* The application error frame the chip returns has LEN 1 and TFI 0x7F. */
#define PN532_TFI_ERROR 0x7F

pn532_hsu_kind_t pn532_hsu_classify(const uint8_t *frame, size_t n, size_t *flen)
{
    if (!frame) return PN532_HSU_INVALID;

    static const uint8_t pre[3] = { 0x00, 0x00, 0xFF };
    for (size_t i = 0; i < 3 && i < n; i++)
        if (frame[i] != pre[i]) return PN532_HSU_INVALID;
    if (n < 5) return PN532_HSU_INCOMPLETE;

    uint8_t b3 = frame[3], b4 = frame[4];

    if (b3 == 0x00 && b4 == 0xFF) {
        if (n < 6) return PN532_HSU_INCOMPLETE;
        if (frame[5] != 0x00) return PN532_HSU_INVALID;
        if (flen) *flen = 6;
        return PN532_HSU_ACK;
    }
    if (b3 == 0xFF && b4 == 0x00) {
        if (n < 6) return PN532_HSU_INCOMPLETE;
        if (frame[5] != 0x00) return PN532_HSU_INVALID;
        if (flen) *flen = 6;
        return PN532_HSU_NACK;
    }
    /* The extended frame (LEN = LCS = FF) is outside what this transport
     * carries; a reader that needs it is a later change. */
    if (b3 == 0xFF && b4 == 0xFF) return PN532_HSU_INVALID;
    if (b3 == 0 || (uint8_t)(b3 + b4) != 0) return PN532_HSU_INVALID;

    uint8_t len = b3;
    size_t total = 7u + len;   /* 00 00 FF LEN LCS [TFI PD...](len) DCS 00 */
    if (n < total) return PN532_HSU_INCOMPLETE;

    uint8_t sum = 0;
    for (size_t i = 0; i <= len; i++) sum = (uint8_t)(sum + frame[5 + i]);
    if (sum != 0) return PN532_HSU_INVALID;
    if (frame[6 + len] != 0x00) return PN532_HSU_INVALID;

    if (flen) *flen = total;
    if (len == 1 && frame[5] == PN532_TFI_ERROR) return PN532_HSU_ERROR;
    return PN532_HSU_INFO;
}

size_t pn532_hsu_wake_len(const uint8_t *in, size_t n)
{
    if (!in || n == 0 || in[0] != 0x55) return 0;
    size_t i = 0;
    while (i < n && in[i] == 0x55) i++;
    while (i < n && in[i] == 0x00) {
        /* The frame's own leading 00 00 FF is not part of the wake: stop as
         * soon as the next three bytes are the frame preamble. */
        if (i + 2 < n && in[i + 1] == 0x00 && in[i + 2] == 0xFF) break;
        i++;
    }
    return i;
}

int pn532_hsu_host_to_chip(const uint8_t *in, size_t n,
                           uint8_t *out, size_t cap, size_t *consumed)
{
    if (!in || !out) return -EINVAL;

    size_t wake = pn532_hsu_wake_len(in, n);
    const uint8_t *frame = in + wake;
    size_t fn = n - wake;

    size_t flen = 0;
    switch (pn532_hsu_classify(frame, fn, &flen)) {
    case PN532_HSU_INCOMPLETE: return -EAGAIN;
    case PN532_HSU_INVALID:    return -EBADMSG;
    default:                   break;
    }
    if (flen > cap) return -ENOBUFS;
    memcpy(out, frame, flen);
    if (consumed) *consumed = wake + flen;
    return (int)flen;
}

int pn532_hsu_chip_to_host(const uint8_t *in, size_t n, uint8_t *out, size_t cap)
{
    if (!in || !out) return -EINVAL;
    if (n < 1 || !(in[0] & PN532_I2C_READY)) return -EAGAIN;

    const uint8_t *frame = in + 1;
    size_t fn = n - 1;

    size_t flen = 0;
    switch (pn532_hsu_classify(frame, fn, &flen)) {
    case PN532_HSU_INCOMPLETE: return -EAGAIN;
    case PN532_HSU_INVALID:    return -EBADMSG;
    default:                   break;
    }
    if (flen > cap) return -ENOBUFS;
    memcpy(out, frame, flen);
    return (int)flen;
}
