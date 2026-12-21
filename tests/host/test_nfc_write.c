/*
 * test_nfc_write — the write API of sdk/nfc/nfc_write.c against a fake PN532
 * that frames its answers the way the chip does and runs a MIFARE Classic 1K
 * behind InDataExchange and InCommunicateThru: a Gen1a card (the 7-bit 0x40 and
 * the 0x43 backdoor), a Gen2/CUID card (block 0 writable after authentication)
 * and a plain card (neither).
 */

#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "duneos/nfc_card.h"
#include "duneos/nfc_write.h"
#include "tassert.h"

#define MAX_LOG   1024
#define MAX_QUEUE 8
#define LOG_DATA  24
#define REG_COUNT 0x10000

typedef struct {
    uint8_t cmd;
    uint8_t n;
    uint8_t d[LOG_DATA];
    uint8_t tx, rx, bf;      /* the CIU registers at the moment of the frame */
} log_t;

typedef struct {
    int      gen1a, gen2;
    uint8_t  uid[4];
    uint8_t  blk[64][16];
    int      selected, authed_sector, open1, open2;
} card_t;

typedef struct {
    card_t  *card;
    log_t    log[MAX_LOG];
    int      n_log;
    int      aborts;
    uint8_t  reg[REG_COUNT];
    uint8_t  q[MAX_QUEUE][300];
    size_t   qlen[MAX_QUEUE];
    int      qn;
} chip_t;

static const uint8_t ACK_FRAME[] = { 0x00, 0x00, 0xFF, 0x00, 0xFF, 0x00 };

static void q_push(chip_t *c, const uint8_t *frame, size_t n)
{
    memcpy(c->q[c->qn] + 1, frame, n);
    c->q[c->qn][0] = 0x01;
    c->qlen[c->qn] = n + 1;
    c->qn++;
}

static void q_resp(chip_t *c, const uint8_t *pd, size_t n)
{
    uint8_t f[300];
    size_t k = 0;
    f[k++] = 0x00; f[k++] = 0x00; f[k++] = 0xFF;
    f[k++] = (uint8_t)(n + 1);
    f[k++] = (uint8_t)(0x100 - (n + 1));
    f[k++] = PN532_TFI_CHIP;
    uint8_t sum = PN532_TFI_CHIP;
    for (size_t i = 0; i < n; i++) { f[k++] = pd[i]; sum = (uint8_t)(sum + pd[i]); }
    f[k++] = (uint8_t)(0x100 - sum);
    f[k++] = 0x00;
    q_push(c, f, k);
}

static void answer(chip_t *c, uint8_t code, uint8_t status, const uint8_t *data, size_t n)
{
    uint8_t pd[300];
    pd[0] = code;
    pd[1] = status;
    if (n) memcpy(pd + 2, data, n);
    q_resp(c, pd, n + 2);
}

static int sector_of(int b) { return b / 4; }

static void drop(card_t *k)
{
    k->selected = 0;
    k->authed_sector = -1;
    k->open1 = k->open2 = 0;
}

static void backdoor(chip_t *c, const uint8_t *d)
{
    card_t *k = c->card;
    int crc_off = !(c->reg[0x6302] & 0x80) && !(c->reg[0x6303] & 0x80);
    static const uint8_t ack[] = { 0x0A };
    if (d[0] == 0x40 && k->gen1a && crc_off && (c->reg[0x633D] & 7) == 7) {
        k->open1 = 1;
        answer(c, 0x43, 0, ack, 1);
    } else if (d[0] == 0x43 && k->gen1a && crc_off && k->open1 && c->reg[0x633D] == 0) {
        k->open2 = 1;
        answer(c, 0x43, 0, ack, 1);
    } else {
        answer(c, 0x43, 0x01, NULL, 0);
    }
}

static void tag_classic(chip_t *c, const uint8_t *d, size_t n)
{
    card_t *k = c->card;
    if (!k->selected) { answer(c, 0x41, 0x01, NULL, 0); return; }
    if ((d[0] == 0x60 || d[0] == 0x61) && n == 12) {
        int s = sector_of(d[1]);
        const uint8_t *t = k->blk[s * 4 + 3];
        const uint8_t *key = d[0] == 0x60 ? t : t + 10;
        if (memcmp(d + 2, key, 6) == 0 && memcmp(d + 8, k->uid, 4) == 0) {
            k->authed_sector = s;
            answer(c, 0x41, 0, NULL, 0);
        } else {
            drop(k);
            answer(c, 0x41, 0x14, NULL, 0);
        }
        return;
    }
    if (d[0] == 0xA0 && n == 18 && d[1] < 64) {
        int b = d[1];
        int allowed = k->open2 || k->authed_sector == sector_of(b);
        if (allowed && b == 0 && !k->open2 && !k->gen2) allowed = 0;
        if (!allowed) { drop(k); answer(c, 0x41, 0x13, NULL, 0); return; }
        memcpy(k->blk[b], d + 2, 16);
        if (b == 0) memcpy(k->uid, d + 2, 4);
        answer(c, 0x41, 0, NULL, 0);
        return;
    }
    drop(k);
    answer(c, 0x41, 0x01, NULL, 0);
}

static void list_answer(chip_t *c, const uint8_t *init, size_t init_n)
{
    card_t *k = c->card;
    uint8_t pd[40];
    if (init_n && (init_n != 4 || memcmp(init, k->uid, 4) != 0)) {
        pd[0] = 0x4B; pd[1] = 0x00;
        q_resp(c, pd, 2);
        return;
    }
    k->selected = 1;
    k->authed_sector = -1;
    k->open1 = k->open2 = 0;
    size_t i = 0;
    pd[i++] = 0x4B; pd[i++] = 0x01; pd[i++] = 0x01;
    pd[i++] = 0x00; pd[i++] = 0x04; pd[i++] = 0x08; pd[i++] = 4;
    memcpy(pd + i, k->uid, 4);
    i += 4;
    q_resp(c, pd, i);
}

static int chip_write(void *ctx, const uint8_t *buf, size_t len)
{
    chip_t *c = ctx;
    if (len == sizeof(ACK_FRAME) && memcmp(buf, ACK_FRAME, len) == 0) {
        c->aborts++;
        c->qn = 0;
        return 0;
    }
    if (len < 8 || buf[5] != PN532_TFI_HOST) { fprintf(stderr, "bad frame\n"); exit(2); }
    uint8_t dlen = (uint8_t)(buf[3] - 2);
    const uint8_t *d = buf + 7;
    uint8_t cmd = buf[6];
    if (c->n_log < MAX_LOG) {
        log_t *l = &c->log[c->n_log++];
        l->cmd = cmd;
        l->n = dlen;
        memcpy(l->d, d, dlen < LOG_DATA ? dlen : LOG_DATA);
        l->tx = c->reg[0x6302];
        l->rx = c->reg[0x6303];
        l->bf = c->reg[0x633D];
    }
    q_push(c, ACK_FRAME, 6);
    switch (cmd) {
    case 0x4A:
        list_answer(c, d + 2, dlen > 2 ? (size_t)dlen - 2 : 0);
        break;
    case 0x52:
        c->card->selected = 0;
        answer(c, 0x53, 0, NULL, 0);
        break;
    case 0x06: {
        uint8_t v = c->reg[(d[0] << 8) | d[1]];
        uint8_t pd[2] = { 0x07, v };
        q_resp(c, pd, 2);
        break;
    }
    case 0x08: {
        c->reg[(d[0] << 8) | d[1]] = d[2];
        uint8_t pd[1] = { 0x09 };
        q_resp(c, pd, 1);
        break;
    }
    case 0x40:
        tag_classic(c, d + 1, (size_t)dlen - 1);
        break;
    case 0x42:
        backdoor(c, d);
        break;
    default:
        fprintf(stderr, "unexpected command %02X\n", cmd);
        exit(2);
    }
    return 0;
}

static int chip_read(void *ctx, uint8_t *buf, size_t len)
{
    chip_t *c = ctx;
    memset(buf, 0, len);
    if (c->qn == 0) return 0;
    if (len == 1) { buf[0] = 0x01; return 0; }
    size_t n = c->qlen[0] < len ? c->qlen[0] : len;
    memcpy(buf, c->q[0], n);
    memmove(c->q[0], c->q[1], (size_t)(MAX_QUEUE - 1) * sizeof(c->q[0]));
    memmove(&c->qlen[0], &c->qlen[1], (MAX_QUEUE - 1) * sizeof(c->qlen[0]));
    c->qn--;
    return 0;
}

static void chip_delay(void *ctx, uint32_t ms) { (void)ctx; (void)ms; }

/* ----- fixtures --------------------------------------------------------------- */

static const uint8_t SRC_UID[4] = { 0x5C, 0xB1, 0x5C, 0x1A };
static const uint8_t FACTORY_TRAILER[10] = { 0xFF, 0x07, 0x80, 0x69 };

static void trailer_of(uint8_t *t, uint8_t ka, uint8_t kb)
{
    memset(t, ka, 6);
    memcpy(t + 6, FACTORY_TRAILER, 4);
    memset(t + 10, kb, 6);
}

static void dump_1k(nfc_dev_t *d)
{
    nfc_dev_init(d, NFC_TYPE_CLASSIC_1K);
    d->uid_len = 4;
    memcpy(d->uid, SRC_UID, 4);
    d->atqa = 0x0004;
    d->sak = 0x08;
    for (int b = 0; b < 64; b++) {
        uint8_t blk[16];
        for (int i = 0; i < 16; i++) blk[i] = (uint8_t)(b * 16 + i);
        if (b == 0) {
            memcpy(blk, SRC_UID, 4);
            blk[4] = SRC_UID[0] ^ SRC_UID[1] ^ SRC_UID[2] ^ SRC_UID[3];
        }
        if (b % 4 == 3) trailer_of(blk, (uint8_t)(0xA0 + b / 4), (uint8_t)(0xB0 + b / 4));
        nfc_classic_set_block(d, b, blk);
    }
}

static void blank_card(card_t *k, int gen1a, int gen2)
{
    memset(k, 0, sizeof(*k));
    k->gen1a = gen1a;
    k->gen2 = gen2;
    memcpy(k->uid, (uint8_t[]){ 0x11, 0x22, 0x33, 0x44 }, 4);
    for (int b = 0; b < 64; b++) {
        memset(k->blk[b], (uint8_t)b, 16);
        if (b % 4 == 3) trailer_of(k->blk[b], 0xFF, 0xFF);
    }
    memcpy(k->blk[0], k->uid, 4);
    k->selected = 1;
    k->authed_sector = -1;
}

static chip_t s_chip;
static pn532_t s_nfc;
static nfc_dev_t s_src;

static void setup(card_t *k)
{
    memset(&s_chip, 0, sizeof(s_chip));
    s_chip.card = k;
    s_chip.reg[0x6302] = 0x80;
    s_chip.reg[0x6303] = 0xA0;
    pn532_transport_t tp = { chip_write, chip_read, chip_delay, &s_chip };
    pn532_init(&s_nfc, &tp);
}

static pn532_target_t target_of(const card_t *k)
{
    pn532_target_t t;
    memset(&t, 0, sizeof(t));
    t.tg = 1;
    t.atqa = 0x0004;
    t.sak = 0x08;
    t.uid_len = 4;
    memcpy(t.uid, k->uid, 4);
    return t;
}

static int count_a0(void)
{
    int n = 0;
    for (int i = 0; i < s_chip.n_log; i++)
        if (s_chip.log[i].cmd == 0x40 && s_chip.log[i].n > 2 && s_chip.log[i].d[1] == 0xA0) n++;
    return n;
}

static int card_equals_src(const card_t *k)
{
    for (int b = 0; b < 64; b++)
        if (memcmp(k->blk[b], s_src.u.cl.data + b * 16, 16) != 0) return 0;
    return 1;
}

/* ----- AC17 ----------------------------------------------------------------------- */

static void test_gen1a(void)
{
    card_t k;
    blank_card(&k, 1, 0);
    setup(&k);
    dump_1k(&s_src);
    pn532_target_t t = target_of(&k);
    CHECK_INT(nfc_write_gen1a(&s_nfc, &s_src, &t, NULL), 0);
    CHECK_INT(count_a0(), 64);
    CHECK(card_equals_src(&k));
    CHECK_INT(s_nfc.tag_write_ok, 0);

    /* the backdoor frames went out with CRC off and the 7-bit framing, and the
     * registers are back where they were */
    int seen40 = 0, seen43 = 0, first_a0 = -1;
    for (int i = 0; i < s_chip.n_log; i++) {
        const log_t *l = &s_chip.log[i];
        if (l->cmd == 0x42 && l->d[0] == 0x40) {
            seen40 = 1;
            CHECK_INT(l->tx & 0x80, 0);
            CHECK_INT(l->rx & 0x80, 0);
            CHECK_INT(l->bf, 0x07);
        }
        if (l->cmd == 0x42 && l->d[0] == 0x43) {
            seen43 = 1;
            CHECK_INT(l->bf, 0x00);
        }
        if (l->cmd == 0x40 && l->d[1] == 0xA0 && first_a0 < 0) {
            first_a0 = i;
            CHECK_INT(l->d[2], 0);
        }
    }
    CHECK(seen40 && seen43);
    CHECK_INT(s_chip.reg[0x6302], 0x80);
    CHECK_INT(s_chip.reg[0x6303], 0xA0);
    CHECK_INT(s_chip.reg[0x633D], 0x00);
}

static void test_gen2(void)
{
    card_t k;
    blank_card(&k, 0, 1);
    setup(&k);
    dump_1k(&s_src);
    pn532_target_t t = target_of(&k);
    CHECK_INT(nfc_write_gen2(&s_nfc, &s_src, &t, NULL), 0);
    CHECK_INT(count_a0(), 64);
    CHECK(card_equals_src(&k));
    CHECK_INT(memcmp(k.uid, SRC_UID, 4), 0);
    CHECK_INT(s_nfc.tag_write_ok, 0);
    int regs = 0;
    for (int i = 0; i < s_chip.n_log; i++) regs += s_chip.log[i].cmd == 0x08;
    CHECK_INT(regs, 0);
}

static void test_gen2_reclone(void)
{
    card_t k;
    blank_card(&k, 0, 1);
    setup(&k);
    dump_1k(&s_src);
    pn532_target_t t = target_of(&k);
    CHECK_INT(nfc_write_gen2(&s_nfc, &s_src, &t, NULL), 0);
    /* the card now carries the dump's keys: a second run opens sectors with them */
    setup(&k);
    t = target_of(&k);
    k.selected = 1;
    CHECK_INT(nfc_write_gen2(&s_nfc, &s_src, &t, NULL), 0);
    CHECK(card_equals_src(&k));
}

static void test_plain_card_refuses_block0(void)
{
    card_t k;
    blank_card(&k, 0, 0);
    setup(&k);
    dump_1k(&s_src);
    pn532_target_t t = target_of(&k);
    CHECK_INT(nfc_write_gen2(&s_nfc, &s_src, &t, NULL), -EIO);
    CHECK_INT(s_nfc.tag_write_ok, 0);
}

static void test_refusals(void)
{
    card_t k;
    pn532_target_t t;

    blank_card(&k, 0, 0);
    setup(&k);
    dump_1k(&s_src);
    t = target_of(&k);
    CHECK_INT(nfc_write_gen1a(&s_nfc, &s_src, &t, NULL), -ENOTSUP);
    CHECK_INT(count_a0(), 0);
    CHECK_INT(s_nfc.tag_write_ok, 0);
    CHECK_INT(s_chip.reg[0x6302], 0x80);
    CHECK_INT(s_chip.reg[0x6303], 0xA0);

    setup(&k);
    dump_1k(&s_src);
    s_src.u.cl.data[4] ^= 0xFF;
    CHECK_INT(nfc_write_gen1a(&s_nfc, &s_src, &t, NULL), -EINVAL);
    CHECK_INT(nfc_write_gen2(&s_nfc, &s_src, &t, NULL), -EINVAL);
    CHECK_INT(s_chip.n_log, 0);

    setup(&k);
    dump_1k(&s_src);
    s_src.u.cl.data[7 * 16 + 7] ^= 0x01;
    CHECK_INT(nfc_write_gen1a(&s_nfc, &s_src, &t, NULL), -EINVAL);
    CHECK_INT(nfc_write_gen2(&s_nfc, &s_src, &t, NULL), -EINVAL);
    CHECK_INT(s_chip.n_log, 0);

    setup(&k);
    dump_1k(&s_src);
    s_src.u.cl.known[9] &= (uint16_t)~(1u << 5);
    CHECK_INT(nfc_write_gen1a(&s_nfc, &s_src, &t, NULL), -EINVAL);
    CHECK_INT(nfc_write_gen2(&s_nfc, &s_src, &t, NULL), -EINVAL);
    CHECK_INT(s_chip.n_log, 0);

    setup(&k);
    dump_1k(&s_src);
    s_src.uid[0] ^= 0x01;
    CHECK_INT(nfc_write_gen2(&s_nfc, &s_src, &t, NULL), -EINVAL);
    CHECK_INT(s_chip.n_log, 0);

    setup(&k);
    nfc_dev_init(&s_src, NFC_TYPE_NTAG215);
    CHECK_INT(nfc_write_gen1a(&s_nfc, &s_src, &t, NULL), -EINVAL);
    CHECK_INT(s_chip.n_log, 0);

    CHECK(nfc_write_check(&s_src) < 0);
}

static void test_target_too_small(void)
{
    card_t k;
    blank_card(&k, 0, 1);
    setup(&k);
    dump_1k(&s_src);
    pn532_target_t t = target_of(&k);
    t.sak = 0x09;
    CHECK_INT(nfc_write_gen2(&s_nfc, &s_src, &t, NULL), -EINVAL);
    CHECK_INT(s_chip.n_log, 0);
}

typedef struct { volatile int cancel; unsigned last, total; } prog_t;

static void on_progress(void *ctx, unsigned done, unsigned total)
{
    prog_t *p = ctx;
    p->last = done;
    p->total = total;
    if (done == 10) p->cancel = 1;
}

static void test_cancel_and_progress(void)
{
    card_t k;
    blank_card(&k, 1, 0);
    setup(&k);
    dump_1k(&s_src);
    pn532_target_t t = target_of(&k);
    prog_t p = { 0, 0, 0 };
    nfc_write_cfg_t cfg = { on_progress, &p, &p.cancel };
    CHECK_INT(nfc_write_gen1a(&s_nfc, &s_src, &t, &cfg), -ECANCELED);
    CHECK_INT(p.last, 10);
    CHECK_INT(p.total, 64);
    CHECK_INT(count_a0(), 10);
    CHECK_INT(s_nfc.tag_write_ok, 0);
    CHECK_INT(s_chip.reg[0x6302], 0x80);
}

static void test_encoder_guard(void)
{
    const uint8_t a0[] = { PN532_CMD_IN_DATA_EXCHANGE, 1, 0xA0, 4 };
    const uint8_t b40[] = { PN532_CMD_IN_COMMUNICATE_THRU, 0x40 };
    uint8_t out[PN532_FRAME_MAX];
    CHECK_INT(pn532_frame_encode(a0, sizeof(a0), out, sizeof(out)), -EPERM);
    CHECK_INT(pn532_frame_encode(b40, sizeof(b40), out, sizeof(out)), -EPERM);
    CHECK(pn532_frame_encode_ex(a0, sizeof(a0), out, sizeof(out), 1) > 0);
    CHECK(pn532_frame_encode_ex(b40, sizeof(b40), out, sizeof(out), 1) > 0);
    const uint8_t diag[] = { 0x00, 0x00 };
    CHECK_INT(pn532_frame_encode_ex(diag, sizeof(diag), out, sizeof(out), 1), -EPERM);
}

int main(void)
{
    test_gen1a();
    test_gen2();
    test_gen2_reclone();
    test_plain_card_refuses_block0();
    test_refusals();
    test_target_too_small();
    test_cancel_and_progress();
    test_encoder_guard();
    return t_report("test_nfc_write");
}
