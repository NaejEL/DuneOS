#pragma once

/*
 * libpn532_hsu — PN532 HSU (host serial) <-> I2C frame transport for the
 * USB-CDC relay (NFC-USB-01). Pure and fd-free: given the raw bytes a host
 * speaks over HSU it yields the bytes to put on the I2C bus, and given the raw
 * bytes an I2C read returns it yields the bytes to send back over HSU.
 *
 * This is a TRANSPORT, not a reader. It carries ANY PN532 information frame
 * verbatim — command byte included — so InDataExchange (0x40) and
 * InCommunicateThru (0x42) pass through, the two commands NFC-01's read-only
 * sdk/nfc/libpn532.c refuses in its encoder. The command whitelist stays
 * confined to that read library; nothing here looks at the command byte.
 *
 * Reference: NXP UM0701-02. The normal information frame
 *   00 00 FF LEN LCS TFI PD... DCS 00
 * is identical on HSU and I2C; the only wire differences this unit absorbs are:
 *   - the I2C transport prepends a one-byte status on every chip->host read
 *     (bit 0 = ready, PN532_I2C_READY); HSU carries no status byte;
 *   - a host wakes the chip over HSU with a 55 55 00... preamble before the
 *     first frame; the I2C side does not need it.
 *
 * Errors follow ADR 001: a non-negative count on success, -errno on failure.
 */

#include <stddef.h>
#include <stdint.h>

#include "duneos/pn532.h"

/* A frame carried here never exceeds a normal information frame. */
#define PN532_HSU_FRAME_MAX PN532_FRAME_MAX

typedef enum {
    PN532_HSU_INVALID = 0,   /* the bytes are not a valid frame */
    PN532_HSU_INCOMPLETE,    /* a valid frame prefix, but not all of it yet */
    PN532_HSU_ACK,           /* 00 00 FF 00 FF 00 */
    PN532_HSU_NACK,          /* 00 00 FF FF 00 00 */
    PN532_HSU_ERROR,         /* application error frame, TFI 7F (00 00 FF 01 FF 7F 81 00) */
    PN532_HSU_INFO,          /* a normal information frame */
} pn532_hsu_kind_t;

/* Classify and validate a frame beginning at frame[0] — no status byte and no
 * wake preamble. For ACK/NACK the postamble is checked; for an information or
 * error frame LCS, the TFI+PD+DCS checksum and the postamble are all checked.
 * When the kind is one of ACK/NACK/ERROR/INFO and `flen` is non-NULL, *flen
 * receives the full frame length in bytes; it is left untouched otherwise. */
pn532_hsu_kind_t pn532_hsu_classify(const uint8_t *frame, size_t n, size_t *flen);

/* Length of a host wake preamble at the front of `in`: a run of 0x55 followed
 * by its 0x00 padding, stopping at the frame preamble 00 00 FF. 0 when `in`
 * does not begin with 0x55. */
size_t pn532_hsu_wake_len(const uint8_t *in, size_t n);

/* Host -> chip. `in` is a host HSU byte stream that may begin with a wake
 * preamble. Strips the preamble, validates the frame behind it (information,
 * ACK or NACK) and copies it verbatim to `out`: the exact bytes to write to
 * the I2C bus. Returns the byte count written to `out`, or
 *   -EINVAL   in or out is NULL
 *   -EAGAIN   the frame is not complete yet (read more and call again)
 *   -EBADMSG  the bytes behind the preamble are not a valid frame
 *   -ENOBUFS  `cap` is smaller than the frame
 * On success, when `consumed` is non-NULL *consumed is how many input bytes the
 * preamble and frame together spanned, so the caller can drop them. */
int pn532_hsu_host_to_chip(const uint8_t *in, size_t n,
                           uint8_t *out, size_t cap, size_t *consumed);

/* Chip -> host. `in` is the raw bytes an I2C read returned, status byte first.
 * When the ready bit is clear it returns -EAGAIN and writes nothing. Otherwise
 * it validates the frame behind the status byte and copies it verbatim (status
 * byte stripped) to `out`: the bytes to send back over HSU. Returns the byte
 * count, or -EINVAL / -EAGAIN / -EBADMSG / -ENOBUFS as above. */
int pn532_hsu_chip_to_host(const uint8_t *in, size_t n, uint8_t *out, size_t cap);
