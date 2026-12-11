/*
 * test_pn532_hsu — the shipped sdk/nfc/libpn532_hsu.c, the HSU<->I2C transport
 * the USB-CDC relay (NFC-USB-01) carries arbitrary PN532 frames over.
 *
 * Every expected byte comes from NXP UM0701-02: normal information frame
 * 00 00 FF LEN LCS TFI PD... DCS 00, LEN + LCS = 0 and TFI + PD + DCS = 0
 * (mod 256), D4 host-to-chip, D5 chip-to-host; ACK 00 00 FF 00 FF 00, NACK
 * 00 00 FF FF 00 00, application error 00 00 FF 01 FF 7F 81 00; over I2C every
 * chip->host read starts with a status byte whose bit 0 means ready; the HSU
 * host wakes the chip with a 55 55 00... preamble.
 */

#include <errno.h>
#include <stdint.h>
#include <string.h>

#include "duneos/pn532_hsu.h"
#include "tassert.h"

/* Build a normal information frame around `pd` (TFI first) into `out`: the
 * same layout both directions speak on the wire. Returns the frame length. */
static size_t make_frame(uint8_t *out, uint8_t tfi, const uint8_t *pd, size_t n)
{
    size_t k = 0;
    out[k++] = 0x00; out[k++] = 0x00; out[k++] = 0xFF;
    out[k++] = (uint8_t)(n + 1);
    out[k++] = (uint8_t)(0x100 - (n + 1));
    out[k++] = tfi;
    uint8_t sum = tfi;
    for (size_t i = 0; i < n; i++) { out[k++] = pd[i]; sum = (uint8_t)(sum + pd[i]); }
    out[k++] = (uint8_t)(0x100 - sum);
    out[k++] = 0x00;
    return k;
}

static const uint8_t ACK[]  = { 0x00, 0x00, 0xFF, 0x00, 0xFF, 0x00 };
static const uint8_t NACK[] = { 0x00, 0x00, 0xFF, 0xFF, 0x00, 0x00 };
static const uint8_t ERRF[] = { 0x00, 0x00, 0xFF, 0x01, 0xFF, 0x7F, 0x81, 0x00 };

/* ----- AC1/AC2: a host command frame -> the exact I2C bytes, verbatim ------- */

/* A command byte carried host->chip->host must come out byte-identical, with
 * no whitelist refusing it. These are the five AC2 names plus a sweep. */
static void roundtrip_cmd(uint8_t cmd, const uint8_t *tail, size_t tn)
{
    uint8_t pd[8];
    size_t pn = 0;
    pd[pn++] = cmd;
    for (size_t i = 0; i < tn; i++) pd[pn++] = tail[i];

    /* host side: an optional wake preamble then the D4 frame. */
    uint8_t host[8 + PN532_HSU_FRAME_MAX];
    size_t hn = 0;
    host[hn++] = 0x55; host[hn++] = 0x55;
    host[hn++] = 0x00; host[hn++] = 0x00; host[hn++] = 0x00;
    size_t frame = make_frame(host + hn, PN532_TFI_HOST, pd, pn);
    size_t full = hn + frame;

    uint8_t i2c[PN532_HSU_FRAME_MAX];
    size_t consumed = 0;
    int w = pn532_hsu_host_to_chip(host, full, i2c, sizeof(i2c), &consumed);
    CHECK_INT(w, (int)frame);
    CHECK_INT(consumed, full);
    /* The I2C bytes are the information frame verbatim — wake stripped, PD
     * unchanged, command byte present. */
    CHECK(memcmp(i2c, host + hn, frame) == 0);
    CHECK_INT(i2c[5], PN532_TFI_HOST);
    CHECK_INT(i2c[6], cmd);

    /* chip side: the response frame (response code = cmd + 1) behind a ready
     * status byte comes back verbatim, status stripped. */
    uint8_t rpd[8];
    size_t rpn = 0;
    rpd[rpn++] = (uint8_t)(cmd + 1);
    rpd[rpn++] = 0x00;
    uint8_t read[1 + PN532_HSU_FRAME_MAX];
    read[0] = PN532_I2C_READY;
    size_t rframe = make_frame(read + 1, PN532_TFI_CHIP, rpd, rpn);

    uint8_t host_out[PN532_HSU_FRAME_MAX];
    int r = pn532_hsu_chip_to_host(read, 1 + rframe, host_out, sizeof(host_out));
    CHECK_INT(r, (int)rframe);
    CHECK(memcmp(host_out, read + 1, rframe) == 0);
    CHECK_INT(host_out[5], PN532_TFI_CHIP);
    CHECK_INT(host_out[6], (uint8_t)(cmd + 1));
}

static void test_roundtrip_named_commands(void)
{
    static const uint8_t list_tail[] = { 0x01, 0x00 };
    static const uint8_t sam_tail[]  = { 0x01, 0x14, 0x01 };
    static const uint8_t data_tail[] = { 0x01, 0x30, 0x04 };   /* InDataExchange read blk 4 */
    static const uint8_t thru_tail[] = { 0x60, 0x00, 0xFF, 0xFF };

    roundtrip_cmd(PN532_CMD_GET_FIRMWARE_VERSION, NULL, 0);
    roundtrip_cmd(PN532_CMD_SAM_CONFIGURATION, sam_tail, sizeof(sam_tail));
    roundtrip_cmd(PN532_CMD_IN_LIST_PASSIVE_TARGET, list_tail, sizeof(list_tail));
    /* The two mfoc/mfcuk command bytes NFC-01's read library refuses: proof
     * the relay path carries them (AC2). */
    roundtrip_cmd(0x40 /* InDataExchange */, data_tail, sizeof(data_tail));
    roundtrip_cmd(0x42 /* InCommunicateThru */, thru_tail, sizeof(thru_tail));
}

/* A full command-byte sweep: every one of the 256 bytes round-trips, so no
 * byte is special-cased or refused by the transport. */
static void test_no_command_whitelist(void)
{
    for (int c = 0; c < 256; c++) {
        uint8_t pd[2] = { (uint8_t)c, 0xAB };
        uint8_t host[PN532_HSU_FRAME_MAX];
        size_t frame = make_frame(host, PN532_TFI_HOST, pd, sizeof(pd));
        uint8_t i2c[PN532_HSU_FRAME_MAX];
        int w = pn532_hsu_host_to_chip(host, frame, i2c, sizeof(i2c), NULL);
        CHECK_INT(w, (int)frame);
        CHECK_INT(i2c[6], (uint8_t)c);
        CHECK_INT(i2c[7], 0xAB);
    }
}

/* AC1: the largest PD this transport carries goes through both directions. */
static void test_max_payload(void)
{
    uint8_t pd[PN532_PD_MAX];
    for (size_t i = 0; i < sizeof(pd); i++) pd[i] = (uint8_t)(i + 1);
    uint8_t host[PN532_HSU_FRAME_MAX];
    size_t frame = make_frame(host, PN532_TFI_HOST, pd, sizeof(pd));
    CHECK_INT(frame, PN532_FRAME_MAX);

    uint8_t i2c[PN532_HSU_FRAME_MAX];
    int w = pn532_hsu_host_to_chip(host, frame, i2c, sizeof(i2c), NULL);
    CHECK_INT(w, (int)frame);
    CHECK(memcmp(i2c, host, frame) == 0);

    /* One byte short of the frame it needs: not enough yet, nothing emitted. */
    CHECK_INT(pn532_hsu_host_to_chip(host, frame - 1, i2c, sizeof(i2c), NULL), -EAGAIN);
    /* The frame is valid but the output buffer cannot hold it. */
    CHECK_INT(pn532_hsu_host_to_chip(host, frame, i2c, frame - 1, NULL), -ENOBUFS);
}

/* ----- AC3: the I2C status byte -------------------------------------------- */

static void test_status_byte(void)
{
    uint8_t read[1 + sizeof(ACK)];
    uint8_t out[PN532_HSU_FRAME_MAX];

    /* Ready: the ACK behind the status byte comes back, status stripped. */
    read[0] = PN532_I2C_READY;
    memcpy(read + 1, ACK, sizeof(ACK));
    CHECK_INT(pn532_hsu_chip_to_host(read, sizeof(read), out, sizeof(out)), (int)sizeof(ACK));
    CHECK(memcmp(out, ACK, sizeof(ACK)) == 0);

    /* Not ready: rejected, nothing emitted, even though a complete ACK sits
     * behind the clear status byte. */
    read[0] = 0x00;
    CHECK_INT(pn532_hsu_chip_to_host(read, sizeof(read), out, sizeof(out)), -EAGAIN);

    /* Other bits may be set alongside bit 0; it is bit 0 that decides. */
    read[0] = 0xFE;   /* ready bit clear */
    CHECK_INT(pn532_hsu_chip_to_host(read, sizeof(read), out, sizeof(out)), -EAGAIN);
    read[0] = 0x03;   /* ready bit set */
    CHECK_INT(pn532_hsu_chip_to_host(read, sizeof(read), out, sizeof(out)), (int)sizeof(ACK));

    /* A status byte and nothing behind it yet. */
    read[0] = PN532_I2C_READY;
    CHECK_INT(pn532_hsu_chip_to_host(read, 1, out, sizeof(out)), -EAGAIN);
    /* No bytes at all. */
    CHECK_INT(pn532_hsu_chip_to_host(read, 0, out, sizeof(out)), -EAGAIN);
}

/* ----- AC3: the HSU wake preamble ------------------------------------------ */

static void test_wake_preamble(void)
{
    /* 55 55 then the standard zero padding, then the frame. */
    uint8_t buf[32];
    size_t k = 0;
    buf[k++] = 0x55; buf[k++] = 0x55;
    for (int i = 0; i < 6; i++) buf[k++] = 0x00;   /* padding zeros */
    size_t frame_at = k;
    static const uint8_t pd[] = { PN532_CMD_SAM_CONFIGURATION, 0x01 };
    size_t frame = make_frame(buf + k, PN532_TFI_HOST, pd, sizeof(pd));
    k += frame;

    /* The wake length stops exactly at the frame's own 00 00 FF. */
    CHECK_INT(pn532_hsu_wake_len(buf, k), frame_at);

    uint8_t i2c[PN532_HSU_FRAME_MAX];
    size_t consumed = 0;
    int w = pn532_hsu_host_to_chip(buf, k, i2c, sizeof(i2c), &consumed);
    CHECK_INT(w, (int)frame);
    CHECK_INT(consumed, k);
    CHECK(memcmp(i2c, buf + frame_at, frame) == 0);

    /* No wake: a bare frame has preamble length 0 and still translates. */
    CHECK_INT(pn532_hsu_wake_len(buf + frame_at, frame), 0);
    w = pn532_hsu_host_to_chip(buf + frame_at, frame, i2c, sizeof(i2c), &consumed);
    CHECK_INT(w, (int)frame);
    CHECK_INT(consumed, frame);

    /* Wake bytes with no frame behind them yet: absorbed, nothing to emit. */
    static const uint8_t wake_only[] = { 0x55, 0x55, 0x00, 0x00 };
    CHECK_INT(pn532_hsu_wake_len(wake_only, sizeof(wake_only)), sizeof(wake_only));
    CHECK_INT(pn532_hsu_host_to_chip(wake_only, sizeof(wake_only), i2c, sizeof(i2c), NULL),
              -EAGAIN);
}

/* ----- AC4: ACK, NACK and the application error frame ---------------------- */

static void test_ack_nack_error(void)
{
    size_t flen;

    /* Classified for what they are, with the right length. */
    flen = 0;
    CHECK_INT(pn532_hsu_classify(ACK, sizeof(ACK), &flen), PN532_HSU_ACK);
    CHECK_INT(flen, sizeof(ACK));
    flen = 0;
    CHECK_INT(pn532_hsu_classify(NACK, sizeof(NACK), &flen), PN532_HSU_NACK);
    CHECK_INT(flen, sizeof(NACK));
    flen = 0;
    CHECK_INT(pn532_hsu_classify(ERRF, sizeof(ERRF), &flen), PN532_HSU_ERROR);
    CHECK_INT(flen, sizeof(ERRF));

    uint8_t out[PN532_HSU_FRAME_MAX];

    /* The chip's ACK then its error frame both relay verbatim to the host. */
    uint8_t read[1 + sizeof(ERRF)];
    read[0] = PN532_I2C_READY;
    memcpy(read + 1, ERRF, sizeof(ERRF));
    CHECK_INT(pn532_hsu_chip_to_host(read, 1 + sizeof(ERRF), out, sizeof(out)),
              (int)sizeof(ERRF));
    CHECK(memcmp(out, ERRF, sizeof(ERRF)) == 0);

    /* A host NACK (retransmit request) relays host->chip verbatim. */
    uint8_t i2c[PN532_HSU_FRAME_MAX];
    int w = pn532_hsu_host_to_chip(NACK, sizeof(NACK), i2c, sizeof(i2c), NULL);
    CHECK_INT(w, (int)sizeof(NACK));
    CHECK(memcmp(i2c, NACK, sizeof(NACK)) == 0);

    /* A host ACK (abort) relays host->chip verbatim. */
    w = pn532_hsu_host_to_chip(ACK, sizeof(ACK), i2c, sizeof(i2c), NULL);
    CHECK_INT(w, (int)sizeof(ACK));
    CHECK(memcmp(i2c, ACK, sizeof(ACK)) == 0);
}

/* ----- malformed frames ---------------------------------------------------- */

static void test_malformed(void)
{
    uint8_t out[PN532_HSU_FRAME_MAX];
    size_t flen = 0;

    /* Wrong preamble. */
    static const uint8_t bad_pre[] = { 0x00, 0x01, 0xFF, 0x02, 0xFE, 0xD4, 0x02, 0x2A, 0x00 };
    CHECK_INT(pn532_hsu_classify(bad_pre, sizeof(bad_pre), &flen), PN532_HSU_INVALID);
    CHECK_INT(pn532_hsu_host_to_chip(bad_pre, sizeof(bad_pre), out, sizeof(out), NULL), -EBADMSG);

    /* Bad LCS. */
    uint8_t good[PN532_HSU_FRAME_MAX];
    static const uint8_t pd[] = { PN532_CMD_GET_FIRMWARE_VERSION };
    size_t g = make_frame(good, PN532_TFI_HOST, pd, sizeof(pd));
    uint8_t b[PN532_HSU_FRAME_MAX];
    memcpy(b, good, g); b[4] = (uint8_t)(b[4] + 1);
    CHECK_INT(pn532_hsu_classify(b, g, NULL), PN532_HSU_INVALID);

    /* Bad DCS. */
    memcpy(b, good, g); b[g - 2] = (uint8_t)(b[g - 2] + 1);
    CHECK_INT(pn532_hsu_classify(b, g, NULL), PN532_HSU_INVALID);

    /* Bad postamble. */
    memcpy(b, good, g); b[g - 1] = 0x01;
    CHECK_INT(pn532_hsu_classify(b, g, NULL), PN532_HSU_INVALID);

    /* The extended frame (LEN = LCS = FF) is refused by this transport. */
    static const uint8_t ext[] = { 0x00, 0x00, 0xFF, 0xFF, 0xFF, 0x00, 0x02, 0xFE,
                                   0xD5, 0x03, 0x28, 0x00 };
    CHECK_INT(pn532_hsu_classify(ext, sizeof(ext), NULL), PN532_HSU_INVALID);

    /* A valid frame prefix is INCOMPLETE, not INVALID. */
    CHECK_INT(pn532_hsu_classify(good, 3, NULL), PN532_HSU_INCOMPLETE);
    CHECK_INT(pn532_hsu_classify(good, g - 1, NULL), PN532_HSU_INCOMPLETE);

    /* A truncated ACK/NACK head reads as a partial information-frame prefix. */
    static const uint8_t head[] = { 0x00, 0x00, 0xFF };
    CHECK_INT(pn532_hsu_classify(head, sizeof(head), NULL), PN532_HSU_INCOMPLETE);

    /* NULL arguments. */
    CHECK_INT(pn532_hsu_classify(NULL, 8, NULL), PN532_HSU_INVALID);
    CHECK_INT(pn532_hsu_host_to_chip(NULL, 8, out, sizeof(out), NULL), -EINVAL);
    CHECK_INT(pn532_hsu_chip_to_host(good, g, NULL, 0), -EINVAL);
}

int main(void)
{
    test_roundtrip_named_commands();
    test_no_command_whitelist();
    test_max_payload();
    test_status_byte();
    test_wake_preamble();
    test_ack_nack_error();
    test_malformed();
    return t_report("test_pn532_hsu");
}
