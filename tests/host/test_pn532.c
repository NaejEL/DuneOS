/*
 * test_pn532 — the shipped sdk/nfc/libpn532.c against a fake transport.
 *
 * Every expected byte below comes from NXP UM0701-02: normal information
 * frame 00 00 FF LEN LCS TFI PD... DCS 00, LEN + LCS = 0 and TFI + PD + DCS
 * = 0 (mod 256), D4 host-to-chip, D5 chip-to-host, response code = command
 * code + 1; ACK 00 00 FF 00 FF 00, NACK 00 00 FF FF 00 00; over I2C every
 * host read starts with a status byte whose bit 0 means ready.
 */

#include <errno.h>
#include <stdint.h>
#include <string.h>

#include "duneos/pn532.h"
#include "tassert.h"

#define MAX_WRITES 16
#define MAX_READS  16
#define MAX_BYTES  (1 + PN532_FRAME_MAX)

/* The fake models the chip's read side: the script is a queue of answers,
 * each starting with its status byte. A not-ready answer is consumed by
 * whatever read sees it. A ready answer survives one-byte status probes and
 * is consumed by the first longer read, as the chip keeps a frame until the
 * host reads it. An exhausted script answers "not ready" forever. */
typedef struct {
    int     n_writes;
    size_t  wlen[MAX_WRITES];
    uint8_t w[MAX_WRITES][MAX_BYTES];

    const uint8_t *script[MAX_READS];
    size_t         script_len[MAX_READS];
    int            n_script;
    int            next;

    int      fail_writes;
    int      reads;
    int      long_reads;
    int      delays;
    uint32_t delay_total;
} fake_t;

static int fake_write(void *ctx, const uint8_t *buf, size_t len)
{
    fake_t *f = ctx;
    if (f->n_writes < MAX_WRITES) {
        f->wlen[f->n_writes] = len;
        memcpy(f->w[f->n_writes], buf, len < MAX_BYTES ? len : MAX_BYTES);
    }
    f->n_writes++;
    if (f->fail_writes > 0) {
        f->fail_writes--;
        return -EIO;
    }
    return 0;
}

static int fake_read(void *ctx, uint8_t *buf, size_t len)
{
    fake_t *f = ctx;
    f->reads++;
    if (len > 1) f->long_reads++;
    memset(buf, 0, len);
    if (f->next >= f->n_script) return 0;
    const uint8_t *a = f->script[f->next];
    size_t n = f->script_len[f->next];
    memcpy(buf, a, n < len ? n : len);
    if (!(a[0] & PN532_I2C_READY) || len > 1) f->next++;
    return 0;
}

static void fake_delay(void *ctx, uint32_t ms)
{
    fake_t *f = ctx;
    f->delays++;
    f->delay_total += ms;
}

static void setup(pn532_t *dev, fake_t *f)
{
    memset(f, 0, sizeof(*f));
    pn532_transport_t tp = { fake_write, fake_read, fake_delay, f };
    pn532_init(dev, &tp);
}

#define PUSH(f, arr) do {                                                     \
    (f)->script[(f)->n_script] = (arr);                                       \
    (f)->script_len[(f)->n_script] = sizeof(arr);                             \
    (f)->n_script++;                                                          \
} while (0)

static const uint8_t R_ACK[]      = { 0x01, 0x00, 0x00, 0xFF, 0x00, 0xFF, 0x00 };
static const uint8_t R_NACK[]     = { 0x01, 0x00, 0x00, 0xFF, 0xFF, 0x00, 0x00 };
static const uint8_t R_BUSY[]     = { 0x00 };
static const uint8_t R_FW[]       = { 0x01, 0x00, 0x00, 0xFF, 0x06, 0xFA, 0xD5,
                                      0x03, 0x32, 0x01, 0x06, 0x07, 0xE8, 0x00 };
static const uint8_t R_SAM[]      = { 0x01, 0x00, 0x00, 0xFF, 0x02, 0xFE, 0xD5,
                                      0x15, 0x16, 0x00 };

#define CHECK_BYTES(got, glen, ...) do {                                      \
    static const uint8_t _want[] = { __VA_ARGS__ };                           \
    CHECK_INT((glen), sizeof(_want));                                         \
    CHECK(memcmp((got), _want, sizeof(_want)) == 0);                          \
} while (0)

/* Build a chip-to-host frame around `pd` with a correct LCS and DCS. */
static size_t make_resp(uint8_t *out, int status, const uint8_t *pd, size_t n)
{
    size_t k = 0;
    if (status >= 0) out[k++] = (uint8_t)status;
    out[k++] = 0x00; out[k++] = 0x00; out[k++] = 0xFF;
    out[k++] = (uint8_t)(n + 1);
    out[k++] = (uint8_t)(0x100 - (n + 1));
    out[k++] = PN532_TFI_CHIP;
    uint8_t sum = PN532_TFI_CHIP;
    for (size_t i = 0; i < n; i++) { out[k++] = pd[i]; sum = (uint8_t)(sum + pd[i]); }
    out[k++] = (uint8_t)(0x100 - sum);
    out[k++] = 0x00;
    return k;
}

/* ----- encode ---------------------------------------------------------------- */

static void test_encode(void)
{
    pn532_t dev;
    fake_t f;
    pn532_fw_t fw;

    setup(&dev, &f);
    PUSH(&f, R_ACK);
    PUSH(&f, R_FW);
    CHECK_INT(pn532_get_firmware(&dev, &fw), 0);
    CHECK_INT(f.n_writes, 1);
    CHECK_BYTES(f.w[0], f.wlen[0], 0x00, 0x00, 0xFF, 0x02, 0xFE, 0xD4, 0x02, 0x2A, 0x00);

    setup(&dev, &f);
    PUSH(&f, R_ACK);
    PUSH(&f, R_SAM);
    CHECK_INT(pn532_wake(&dev), 0);
    CHECK_INT(f.n_writes, 1);
    CHECK_BYTES(f.w[0], f.wlen[0],
                0x00, 0x00, 0xFF, 0x05, 0xFB, 0xD4, 0x14, 0x01, 0x14, 0x01, 0x02, 0x00);

    setup(&dev, &f);
    PUSH(&f, R_ACK);
    CHECK_INT(pn532_list_start(&dev), 0);
    CHECK_INT(f.n_writes, 1);
    CHECK_BYTES(f.w[0], f.wlen[0],
                0x00, 0x00, 0xFF, 0x04, 0xFC, 0xD4, 0x4A, 0x01, 0x00, 0xE1, 0x00);

    /* Empty and oversized payloads: an error, and nothing written either to
     * the output buffer or to the bus. */
    uint8_t out[PN532_FRAME_MAX + 8];
    uint8_t big[PN532_PD_MAX + 1];
    memset(big, 0, sizeof(big));
    big[0] = PN532_CMD_IN_LIST_PASSIVE_TARGET;
    memset(out, 0xAA, sizeof(out));
    CHECK(pn532_frame_encode(big, 0, out, sizeof(out)) < 0);
    CHECK(pn532_frame_encode(big, sizeof(big), out, sizeof(out)) < 0);
    CHECK_INT(out[0], 0xAA);
    CHECK_INT(out[sizeof(out) - 1], 0xAA);
    CHECK_INT(pn532_frame_encode(big, PN532_PD_MAX, out, sizeof(out)), PN532_PD_MAX + 8);
    CHECK_INT(out[3], 0xFF);
    CHECK_INT(out[4], 0x01);

    setup(&dev, &f);
    CHECK(pn532_send(&dev, big, 0, PN532_ACK_TIMEOUT_MS) < 0);
    CHECK(pn532_send(&dev, big, sizeof(big), PN532_ACK_TIMEOUT_MS) < 0);
    CHECK_INT(f.n_writes, 0);
    CHECK_INT(f.reads, 0);
}

/* ----- decode ---------------------------------------------------------------- */

static void test_decode(void)
{
    const uint8_t *pd;
    static const uint8_t ok[] = { 0x00, 0x00, 0xFF, 0x06, 0xFA, 0xD5, 0x03, 0x32,
                                  0x01, 0x06, 0x07, 0xE8, 0x00 };
    CHECK_INT(pn532_frame_decode(ok, sizeof(ok), PN532_CMD_GET_FIRMWARE_VERSION, &pd), 5);
    CHECK_INT(pd[-1], 0xD5);
    CHECK_BYTES(pd, 5, 0x03, 0x32, 0x01, 0x06, 0x07);

    uint8_t b[sizeof(ok)];
    int rc;

    memcpy(b, ok, sizeof(b)); b[4] = 0xFB;
    rc = pn532_frame_decode(b, sizeof(b), PN532_CMD_GET_FIRMWARE_VERSION, &pd);
    CHECK(rc == -EBADMSG || rc == -EPROTO);

    memcpy(b, ok, sizeof(b)); b[11] = 0xE9;
    rc = pn532_frame_decode(b, sizeof(b), PN532_CMD_GET_FIRMWARE_VERSION, &pd);
    CHECK(rc == -EBADMSG || rc == -EPROTO);

    /* TFI D4 with the DCS recomputed, so only the direction is wrong. */
    memcpy(b, ok, sizeof(b)); b[5] = 0xD4; b[11] = 0xE9;
    rc = pn532_frame_decode(b, sizeof(b), PN532_CMD_GET_FIRMWARE_VERSION, &pd);
    CHECK(rc == -EBADMSG || rc == -EPROTO);

    /* A valid GetFirmwareVersion answer offered as the SAMConfiguration one. */
    rc = pn532_frame_decode(ok, sizeof(ok), PN532_CMD_SAM_CONFIGURATION, &pd);
    CHECK(rc == -EBADMSG || rc == -EPROTO);

    rc = pn532_frame_decode(ok, 11, PN532_CMD_GET_FIRMWARE_VERSION, &pd);
    CHECK(rc == -EBADMSG || rc == -EPROTO);

    memcpy(b, ok, sizeof(b)); b[2] = 0xFE;
    rc = pn532_frame_decode(b, sizeof(b), PN532_CMD_GET_FIRMWARE_VERSION, &pd);
    CHECK(rc == -EBADMSG || rc == -EPROTO);

    static const uint8_t err[] = { 0x00, 0x00, 0xFF, 0x01, 0xFF, 0x7F, 0x81, 0x00 };
    CHECK_INT(pn532_frame_decode(err, sizeof(err), PN532_CMD_GET_FIRMWARE_VERSION, &pd), -EIO);

    /* Q6: extended information frame. */
    static const uint8_t ext[] = { 0x00, 0x00, 0xFF, 0xFF, 0xFF, 0x00, 0x02, 0xFE,
                                   0xD5, 0x03, 0x28, 0x00 };
    CHECK_INT(pn532_frame_decode(ext, sizeof(ext), PN532_CMD_GET_FIRMWARE_VERSION, &pd), -EBADMSG);

    /* The chip's error frame through the command path is the same -EIO. */
    pn532_t dev;
    fake_t f;
    pn532_fw_t fw;
    static const uint8_t r_err[] = { 0x01, 0x00, 0x00, 0xFF, 0x01, 0xFF, 0x7F, 0x81, 0x00 };
    setup(&dev, &f);
    PUSH(&f, R_ACK);
    PUSH(&f, r_err);
    CHECK_INT(pn532_get_firmware(&dev, &fw), -EIO);
}

/* ----- ACK ------------------------------------------------------------------- */

static void test_ack(void)
{
    CHECK_INT(pn532_frame_ack(R_ACK + 1, PN532_ACK_LEN), PN532_FRAME_ACK);
    CHECK_INT(pn532_frame_ack(R_NACK + 1, PN532_ACK_LEN), PN532_FRAME_NACK);
    CHECK_INT(pn532_frame_ack(R_FW + 1, PN532_ACK_LEN), PN532_FRAME_OTHER);

    pn532_t dev;
    fake_t f;
    pn532_fw_t fw;

    /* NACK: the command fails and its response is never read. */
    setup(&dev, &f);
    PUSH(&f, R_NACK);
    PUSH(&f, R_FW);
    CHECK_INT(pn532_get_firmware(&dev, &fw), -EAGAIN);
    CHECK_INT(f.long_reads, 1);
    CHECK_INT(f.next, 1);

    /* Anything else in the ACK slot, here the response itself. */
    setup(&dev, &f);
    PUSH(&f, R_FW);
    PUSH(&f, R_FW);
    CHECK_INT(pn532_get_firmware(&dev, &fw), -EPROTO);
    CHECK_INT(f.long_reads, 1);
    CHECK_INT(f.next, 1);

    /* The abort is the ACK frame and nothing else. */
    setup(&dev, &f);
    CHECK_INT(pn532_abort(&dev), 0);
    CHECK_INT(f.n_writes, 1);
    CHECK_BYTES(f.w[0], f.wlen[0], 0x00, 0x00, 0xFF, 0x00, 0xFF, 0x00);
    CHECK_INT(f.reads, 0);
}

/* ----- I2C status byte ------------------------------------------------------- */

static void test_status_byte(void)
{
    pn532_t dev;
    fake_t f;
    pn532_fw_t fw;

    /* Not-ready reads carry a well-formed NACK behind the status byte: if the
     * library looked past bit 0 it would fail with -EAGAIN. */
    static const uint8_t busy_nack[] = { 0x00, 0x00, 0x00, 0xFF, 0xFF, 0x00, 0x00 };
    setup(&dev, &f);
    PUSH(&f, busy_nack);
    PUSH(&f, R_ACK);
    PUSH(&f, R_BUSY);
    PUSH(&f, R_BUSY);
    PUSH(&f, R_FW);
    CHECK_INT(pn532_get_firmware(&dev, &fw), 0);
    CHECK_INT(f.delays, 3);
    CHECK_INT(f.delay_total, 3 * PN532_POLL_MS);
    CHECK_INT(fw.ic, 0x32);

    /* Never ready within the caller's timeout, a complete response sitting
     * behind each not-ready status byte. */
    uint8_t busy_fw[sizeof(R_FW)];
    memcpy(busy_fw, R_FW, sizeof(busy_fw));
    busy_fw[0] = 0x00;
    setup(&dev, &f);
    PUSH(&f, R_ACK);
    PUSH(&f, busy_fw);
    PUSH(&f, busy_fw);
    PUSH(&f, busy_fw);
    pn532_target_t t;
    CHECK_INT(pn532_list_start(&dev), 0);
    CHECK_INT(pn532_list_poll(&dev, &t, 200), -ETIMEDOUT);
    CHECK_INT(f.delay_total, 200);
    CHECK_INT(f.long_reads, 1);

    /* No ACK at all within PN532_ACK_TIMEOUT_MS. */
    setup(&dev, &f);
    CHECK_INT(pn532_get_firmware(&dev, &fw), -ETIMEDOUT);
    CHECK(f.delay_total >= PN532_ACK_TIMEOUT_MS);
    CHECK(f.delay_total <= PN532_ACK_TIMEOUT_MS + PN532_POLL_MS);
}

/* ----- GetFirmwareVersion, wake-up --------------------------------------------- */

static void test_firmware(void)
{
    pn532_t dev;
    fake_t f;
    pn532_fw_t fw;

    setup(&dev, &f);
    PUSH(&f, R_ACK);
    PUSH(&f, R_FW);
    CHECK_INT(pn532_get_firmware(&dev, &fw), 0);
    CHECK_INT(fw.ic, 0x32);
    CHECK_INT(fw.ver, 1);
    CHECK_INT(fw.rev, 6);
    CHECK_INT(fw.support, 0x07);

    /* Another IC is reported as read; the app decides. */
    uint8_t other[32];
    static const uint8_t pd[] = { 0x03, 0x31, 0x01, 0x04, 0x07 };
    size_t n = make_resp(other, 0x01, pd, sizeof(pd));
    setup(&dev, &f);
    PUSH(&f, R_ACK);
    f.script[1] = other; f.script_len[1] = n; f.n_script = 2;
    CHECK_INT(pn532_get_firmware(&dev, &fw), 0);
    CHECK_INT(fw.ic, 0x31);
    CHECK_INT(fw.ver, 1);
    CHECK_INT(fw.rev, 4);

    /* Q4: the first exchange after power-up is retried once on NACK... */
    setup(&dev, &f);
    PUSH(&f, R_NACK);
    PUSH(&f, R_ACK);
    PUSH(&f, R_SAM);
    CHECK_INT(pn532_wake(&dev), 0);
    CHECK_INT(f.n_writes, 2);
    CHECK(memcmp(f.w[0], f.w[1], f.wlen[0]) == 0);

    /* ...and gives up after the second failure. */
    setup(&dev, &f);
    PUSH(&f, R_NACK);
    PUSH(&f, R_NACK);
    PUSH(&f, R_ACK);
    PUSH(&f, R_SAM);
    CHECK_INT(pn532_wake(&dev), -EAGAIN);
    CHECK_INT(f.n_writes, 2);

    /* An I2C address NACK while the chip wakes up is -EIO from the bus: retried once. */
    setup(&dev, &f);
    f.fail_writes = 1;
    PUSH(&f, R_ACK);
    PUSH(&f, R_SAM);
    CHECK_INT(pn532_wake(&dev), 0);
    CHECK_INT(f.n_writes, 2);

    setup(&dev, &f);
    f.fail_writes = 2;
    CHECK_INT(pn532_wake(&dev), -EIO);
    CHECK_INT(f.n_writes, 2);
}

/* ----- InListPassiveTarget ------------------------------------------------------ */

static void test_list(void)
{
    pn532_target_t t;

    static const uint8_t none[] = { 0x4B, 0x00 };
    CHECK_INT(pn532_parse_target(none, sizeof(none), &t), 0);

    static const uint8_t classic[] = { 0x4B, 0x01, 0x01, 0x00, 0x04, 0x08, 0x04,
                                       0xDE, 0xAD, 0xBE, 0xEF };
    static const uint8_t ultra[] = { 0x4B, 0x01, 0x01, 0x00, 0x44, 0x00, 0x07,
                                     0x04, 0x11, 0x22, 0x33, 0x44, 0x55, 0x66 };

    /* Through the transport, so the frame checksums are part of the path. */
    pn532_t dev;
    fake_t f;
    uint8_t r_classic[64], r_ultra[64], r_none[32];
    size_t nc = make_resp(r_classic, 0x01, classic, sizeof(classic));
    size_t nu = make_resp(r_ultra, 0x01, ultra, sizeof(ultra));
    size_t nn = make_resp(r_none, 0x01, none, sizeof(none));

    setup(&dev, &f);
    PUSH(&f, R_ACK);
    f.script[f.n_script] = r_classic; f.script_len[f.n_script++] = nc;
    CHECK_INT(pn532_list_start(&dev), 0);
    CHECK_INT(pn532_list_poll(&dev, &t, 200), 1);
    CHECK_INT(t.uid_len, 4);
    CHECK_BYTES(t.uid, t.uid_len, 0xDE, 0xAD, 0xBE, 0xEF);
    CHECK_INT(t.atqa, 0x0004);
    CHECK_INT(t.sak, 0x08);
    CHECK_INT(t.tg, 1);

    setup(&dev, &f);
    PUSH(&f, R_ACK);
    PUSH(&f, R_BUSY);
    f.script[f.n_script] = r_ultra; f.script_len[f.n_script++] = nu;
    CHECK_INT(pn532_list_start(&dev), 0);
    CHECK_INT(pn532_list_poll(&dev, &t, 200), 1);
    CHECK_INT(t.uid_len, 7);
    CHECK_BYTES(t.uid, t.uid_len, 0x04, 0x11, 0x22, 0x33, 0x44, 0x55, 0x66);
    CHECK_INT(t.atqa, 0x0044);
    CHECK_INT(t.sak, 0x00);

    setup(&dev, &f);
    f.script[0] = r_none; f.script_len[0] = nn; f.n_script = 1;
    CHECK_INT(pn532_list_poll(&dev, &t, 200), 0);

    uint8_t bad[sizeof(ultra)];
    memcpy(bad, ultra, sizeof(bad));
    bad[6] = 11;
    CHECK_INT(pn532_parse_target(bad, sizeof(bad), &t), -EBADMSG);
    bad[6] = 8;
    CHECK_INT(pn532_parse_target(bad, sizeof(bad), &t), -EBADMSG);
    bad[6] = 7;
    CHECK_INT(pn532_parse_target(bad, sizeof(bad), &t), 1);
    CHECK_INT(pn532_parse_target(ultra, 6, &t), -EBADMSG);
}

/* ----- card type, read-only property ---------------------------------------------- */

static void test_card_type(void)
{
    CHECK_STR(pn532_card_type(0x00), "MIFARE Ultralight/NTAG");
    CHECK_STR(pn532_card_type(0x08), "MIFARE Classic 1K");
    CHECK_STR(pn532_card_type(0x09), "MIFARE Mini");
    CHECK_STR(pn532_card_type(0x18), "MIFARE Classic 4K");
    CHECK_STR(pn532_card_type(0x20), "ISO14443-4");
    CHECK_STR(pn532_card_type(0x01), "Unknown");
    CHECK_STR(pn532_card_type(0x28), "Unknown");
}

/* The vocabulary, written out here on purpose: it must not follow whatever the
 * header says, or a command added by mistake would also pass the test. */
static const uint8_t WHITELIST[] = { 0x02, 0x14, 0x4A, 0x06, 0x08, 0x32,
                                     0x40, 0x42, 0x52, 0x8C, 0x86, 0x8E };

static int in_whitelist(int c)
{
    for (size_t i = 0; i < sizeof(WHITELIST); i++)
        if (WHITELIST[i] == c) return 1;
    return 0;
}

static void test_whitelist(void)
{
    pn532_t dev;
    fake_t f;
    uint8_t out[PN532_FRAME_MAX];

    static const uint8_t header_list[] = { PN532_CMD_ALLOWED };
    CHECK_INT(sizeof(header_list), sizeof(WHITELIST));
    for (size_t i = 0; i < sizeof(header_list); i++) CHECK(in_whitelist(header_list[i]));

    for (int c = 0; c < 256; c++) {
        uint8_t pd[3] = { (uint8_t)c, 0x01, 0x00 };
        int allowed = in_whitelist(c);
        CHECK_INT(pn532_cmd_allowed((uint8_t)c), allowed);
        setup(&dev, &f);
        PUSH(&f, R_ACK);
        int rc = pn532_send(&dev, pd, sizeof(pd), PN532_ACK_TIMEOUT_MS);
        if (allowed) {
            CHECK_INT(rc, 0);
            CHECK_INT(f.n_writes, 1);
        } else {
            CHECK_INT(rc, -EPERM);
            CHECK_INT(f.n_writes, 0);
            CHECK_INT(pn532_frame_encode(pd, sizeof(pd), out, sizeof(out)), -EPERM);
        }
    }

    /* Diagnose, PowerDown and WriteGPIO by name. */
    static const uint8_t diag[] = { 0x00, 0x00 }, power[] = { 0x16, 0xF0 }, gpio[] = { 0x0C, 0x80 };
    setup(&dev, &f);
    CHECK_INT(pn532_send(&dev, diag, sizeof(diag), PN532_ACK_TIMEOUT_MS), -EPERM);
    CHECK_INT(pn532_send(&dev, power, sizeof(power), PN532_ACK_TIMEOUT_MS), -EPERM);
    CHECK_INT(pn532_send(&dev, gpio, sizeof(gpio), PN532_ACK_TIMEOUT_MS), -EPERM);
    CHECK_INT(f.n_writes, 0);
}

static void test_original_frames_unchanged(void)
{
    uint8_t out[PN532_FRAME_MAX];
    static const uint8_t fw[]  = { 0x02 };
    static const uint8_t sam[] = { 0x14, 0x01, 0x14, 0x01 };
    static const uint8_t lst[] = { 0x4A, 0x01, 0x00 };
    int n = pn532_frame_encode(fw, sizeof(fw), out, sizeof(out));
    CHECK_BYTES(out, n, 0x00, 0x00, 0xFF, 0x02, 0xFE, 0xD4, 0x02, 0x2A, 0x00);
    n = pn532_frame_encode(sam, sizeof(sam), out, sizeof(out));
    CHECK_BYTES(out, n, 0x00, 0x00, 0xFF, 0x05, 0xFB, 0xD4, 0x14, 0x01, 0x14, 0x01, 0x02, 0x00);
    n = pn532_frame_encode(lst, sizeof(lst), out, sizeof(out));
    CHECK_BYTES(out, n, 0x00, 0x00, 0xFF, 0x04, 0xFC, 0xD4, 0x4A, 0x01, 0x00, 0xE1, 0x00);
}

static void test_tag_opcodes(void)
{
    uint8_t out[PN532_FRAME_MAX];
    static const uint8_t bad[] = { 0xA0, 0xA2, 0xA8, 0xB0, 0xC0, 0xC1, 0xC2, 0x40, 0x43 };
    for (size_t i = 0; i < sizeof(bad); i++) {
        const uint8_t thru[] = { PN532_CMD_IN_COMMUNICATE_THRU, bad[i], 0x04 };
        const uint8_t dx[] = { PN532_CMD_IN_DATA_EXCHANGE, 0x01, bad[i], 0x04 };
        CHECK_INT(pn532_tag_op_modifies(bad[i]), 1);
        CHECK_INT(pn532_frame_encode(thru, sizeof(thru), out, sizeof(out)), -EPERM);
        CHECK_INT(pn532_frame_encode(dx, sizeof(dx), out, sizeof(out)), -EPERM);
    }
    static const uint8_t good[] = { 0x30, 0x60, 0x61, 0x1B, 0x3C, 0x39, 0x1A, 0x90 };
    for (size_t i = 0; i < sizeof(good); i++) {
        const uint8_t thru[] = { PN532_CMD_IN_COMMUNICATE_THRU, good[i], 0x04 };
        CHECK_INT(pn532_tag_op_modifies(good[i]), 0);
        CHECK(pn532_frame_encode(thru, sizeof(thru), out, sizeof(out)) > 0);
    }

    pn532_t dev;
    fake_t f;
    setup(&dev, &f);
    static const uint8_t wr[] = { 0xA2, 0x04, 1, 2, 3, 4 };
    uint8_t rx[4];
    CHECK_INT(pn532_communicate_thru(&dev, wr, sizeof(wr), rx, sizeof(rx)), -EPERM);
    static const uint8_t mfw[] = { 0xA0, 0x04 };
    CHECK_INT(pn532_data_exchange(&dev, 1, mfw, sizeof(mfw), rx, sizeof(rx)), -EPERM);
    CHECK_INT(f.n_writes, 0);
}

static void test_parse_ats_and_felica(void)
{
    pn532_target_t t;

    /* 4B NbTg Tg ATQA(2) SAK NFCIDLen UID ATS(len includes itself) */
    static const uint8_t iso4[] = { 0x4B, 0x01, 0x01, 0x03, 0x44, 0x20, 0x04, 0xDE, 0xAD, 0xBE, 0xEF,
                                    0x06, 0x75, 0x77, 0x81, 0x02, 0x80 };
    CHECK_INT(pn532_parse_target(iso4, sizeof(iso4), &t), 1);
    CHECK_INT(t.ats_len, 6);
    CHECK_INT(t.ats[0], 0x06);
    CHECK_INT(t.ats[5], 0x80);
    CHECK_INT(t.sak, 0x20);
    CHECK_INT(t.uid_len, 4);
    CHECK_INT(t.kind, PN532_TARGET_A);

    static const uint8_t plain[] = { 0x4B, 0x01, 0x01, 0x00, 0x04, 0x08, 0x04, 1, 2, 3, 4 };
    CHECK_INT(pn532_parse_target(plain, sizeof(plain), &t), 1);
    CHECK_INT(t.ats_len, 0);

    uint8_t over[sizeof(iso4)];
    memcpy(over, iso4, sizeof(iso4));
    over[11] = 0x07;
    CHECK_INT(pn532_parse_target(over, sizeof(over), &t), -EBADMSG);
    over[11] = 0x00;
    CHECK_INT(pn532_parse_target(over, sizeof(over), &t), -EBADMSG);
    over[11] = 0x29;
    CHECK_INT(pn532_parse_target(over, sizeof(over), &t), -EBADMSG);

    /* 4B NbTg Tg POL_RES-len RespCode IDm(8) PMm(8) SysCode(2) */
    static const uint8_t fel[] = { 0x4B, 0x01, 0x01, 0x14, 0x01,
                                   0x01, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07,
                                   0x10, 0x0B, 0x4B, 0x42, 0x84, 0x85, 0xD0, 0xFF,
                                   0x12, 0xFC };
    CHECK_INT(pn532_parse_target_brty(fel, sizeof(fel), PN532_BRTY_212F, &t), 1);
    CHECK_INT(t.kind, PN532_TARGET_FELICA);
    CHECK_INT(t.uid_len, 8);
    CHECK_INT(t.uid[0], 0x01);
    CHECK_INT(t.uid[7], 0x07);
    CHECK_INT(t.pmm[0], 0x10);
    CHECK_INT(t.pmm[7], 0xFF);
    CHECK_INT(t.sys_code, 0x12FC);
    CHECK_INT(pn532_parse_target_brty(fel, sizeof(fel) - 4, PN532_BRTY_212F, &t), -EBADMSG);

    static const uint8_t none[] = { 0x4B, 0x00 };
    CHECK_INT(pn532_parse_target_brty(none, sizeof(none), PN532_BRTY_212F, &t), 0);

    static const uint8_t typeb[] = { 0x4B, 0x01, 0x01, 0x50, 0xAA, 0xBB, 0xCC, 0xDD, 0, 0, 0, 0, 0, 0, 0 };
    CHECK_INT(pn532_parse_target_brty(typeb, sizeof(typeb), PN532_BRTY_106B, &t), 1);
    CHECK_INT(t.kind, PN532_TARGET_B);
    CHECK_INT(t.uid[0], 0xAA);
}

int main(void)
{
    test_encode();
    test_decode();
    test_ack();
    test_status_byte();
    test_firmware();
    test_list();
    test_card_type();
    test_whitelist();
    test_original_frames_unchanged();
    test_tag_opcodes();
    test_parse_ats_and_felica();
    return t_report("test_pn532");
}
