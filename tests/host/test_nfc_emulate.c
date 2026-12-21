/*
 * test_nfc_emulate — Emulate NDEF of sdk/nfc/nfc_emulate.c against a fake
 * initiator behind a frame-level fake PN532: TgInitAsTarget answers with the
 * first command APDU of a script, every TgSetData is logged and acknowledged,
 * every TgGetData brings the next one.
 */

#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "duneos/nfc_emulate.h"
#include "duneos/nfc_file.h"
#include "duneos/nfc_ndef.h"
#include "tassert.h"

#define MAX_QUEUE 8
#define SCRIPT_MAX 16
#define LOG_MAX 32

typedef struct {
    uint8_t cmd;
    uint8_t n;
    uint8_t d[96];
} log_t;

typedef struct {
    uint8_t  apdu[SCRIPT_MAX][80];
    uint8_t  apdu_len[SCRIPT_MAX];
    int      n_apdu, next;
    log_t    log[LOG_MAX];
    int      n_log;
    uint8_t  tg_init[48];
    uint8_t  tg_init_len;
    int      aborts, inits;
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

static void next_apdu(chip_t *c, uint8_t code, uint8_t head_len)
{
    if (c->next >= c->n_apdu) return;
    uint8_t pd[100];
    size_t n = 0;
    pd[n++] = code;
    if (head_len == 2) { pd[n++] = 0x00; }
    if (head_len == 1) { pd[n++] = 0x00; }
    memcpy(pd + n, c->apdu[c->next], c->apdu_len[c->next]);
    n += c->apdu_len[c->next];
    c->next++;
    q_resp(c, pd, n);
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
    if (c->n_log < LOG_MAX) {
        log_t *l = &c->log[c->n_log++];
        l->cmd = cmd;
        l->n = dlen;
        memcpy(l->d, d, dlen < sizeof(l->d) ? dlen : sizeof(l->d));
    }
    q_push(c, ACK_FRAME, 6);
    switch (cmd) {
    case 0x8C:
        c->inits++;
        c->tg_init_len = dlen;
        memcpy(c->tg_init, d, dlen < sizeof(c->tg_init) ? dlen : sizeof(c->tg_init));
        next_apdu(c, 0x8D, 1);
        break;
    case 0x8E: {
        uint8_t pd[2] = { 0x8F, 0x00 };
        q_resp(c, pd, 2);
        break;
    }
    case 0x86:
        next_apdu(c, 0x87, 1);
        break;
    case 0x52: {
        uint8_t pd[2] = { 0x53, 0x00 };
        q_resp(c, pd, 2);
        break;
    }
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

static void script(chip_t *c, const uint8_t *apdu, size_t n)
{
    memcpy(c->apdu[c->n_apdu], apdu, n);
    c->apdu_len[c->n_apdu++] = (uint8_t)n;
}

#define SCRIPT(c, ...) do { const uint8_t _a[] = { __VA_ARGS__ }; script(c, _a, sizeof(_a)); } while (0)

/* ----- the fixture ------------------------------------------------------------ */

static char *slurp(const char *path, size_t *len)
{
    FILE *f = fopen(path, "rb");
    if (!f) { fprintf(stderr, "cannot open %s\n", path); exit(2); }
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    char *b = malloc((size_t)n + 1);
    if (fread(b, 1, (size_t)n, f) != (size_t)n) exit(2);
    fclose(f);
    *len = (size_t)n;
    return b;
}

static nfc_dev_t s_dev;
static chip_t s_chip;
static pn532_t s_nfc;
static nfc_emu_t s_emu;

static void load(const char *name)
{
    char path[96];
    size_t n;
    snprintf(path, sizeof(path), "fixtures/nfc/%s", name);
    char *text = slurp(path, &n);
    if (nfc_file_parse(text, n, &s_dev) != 0) { fprintf(stderr, "bad fixture\n"); exit(2); }
    free(text);
}

static const log_t *set_data(int i)
{
    int seen = 0;
    for (int k = 0; k < s_chip.n_log; k++)
        if (s_chip.log[k].cmd == 0x8E && seen++ == i) return &s_chip.log[k];
    return NULL;
}

static int sw(const log_t *l)
{
    return (l->d[l->n - 2] << 8) | l->d[l->n - 1];
}

/* ----- AC19 ------------------------------------------------------------------- */

static void test_ndef_url(void)
{
    load("ntag215_ndef_url.nfc");
    size_t off, mlen;
    const uint8_t *mem = s_dev.u.ul.data + 16;
    CHECK_INT(nfc_ndef_find(mem, (size_t)(s_dev.u.ul.pages_read - 4) * 4, &off, &mlen), 1);

    memset(&s_chip, 0, sizeof(s_chip));
    SCRIPT(&s_chip, 0x00, 0xA4, 0x04, 0x00, 0x07, 0xD2, 0x76, 0x00, 0x00, 0x85, 0x01, 0x01, 0x00);
    SCRIPT(&s_chip, 0x00, 0xA4, 0x00, 0x0C, 0x02, 0xE1, 0x03);
    SCRIPT(&s_chip, 0x00, 0xB0, 0x00, 0x00, 0x0F);
    SCRIPT(&s_chip, 0x00, 0xA4, 0x00, 0x0C, 0x02, 0xE1, 0x04);
    SCRIPT(&s_chip, 0x00, 0xB0, 0x00, 0x00, 0x02);
    SCRIPT(&s_chip, 0x00, 0xB0, 0x00, 0x02, (uint8_t)mlen);
    SCRIPT(&s_chip, 0x00, 0xD6, 0x00, 0x00, 0x02, 0x00, 0x00);
    SCRIPT(&s_chip, 0x00, 0xA4, 0x04, 0x00, 0x07, 0xD2, 0x76, 0x00, 0x00, 0x85, 0x01, 0x02, 0x00);
    pn532_transport_t tp = { chip_write, chip_read, chip_delay, &s_chip };
    pn532_init(&s_nfc, &tp);
    volatile int cancel = 0;
    const uint8_t uid3[3] = { 0xAA, 0xBB, 0xCC };
    CHECK_INT(nfc_emu_init(&s_emu, &s_nfc, &s_dev, uid3, &cancel), 0);

    int steps = 0;
    while (s_emu.apdus < 8 && steps++ < 200)
        CHECK(nfc_emu_step(&s_emu) == NFC_EMU_MORE);
    CHECK_INT(s_emu.apdus, 8);

    /* TgInitAsTarget: passive PICC only, the SENS_RES, the three UID bytes and
     * SEL_RES 0x20 (ISO-DEP) */
    CHECK_INT(s_chip.inits, 1);
    CHECK_INT(s_chip.tg_init[0], 0x05);
    CHECK_INT(s_chip.tg_init[1], 0x04);
    CHECK_INT(s_chip.tg_init[2], 0x00);
    CHECK_INT(memcmp(s_chip.tg_init + 3, uid3, 3), 0);
    CHECK_INT(s_chip.tg_init[6], 0x20);

    const log_t *l;
    CHECK((l = set_data(0)) != NULL && sw(l) == 0x9000 && l->n == 2);
    CHECK((l = set_data(1)) != NULL && sw(l) == 0x9000);
    CHECK((l = set_data(2)) != NULL && sw(l) == 0x9000 && l->n == 15 + 2);
    if (l) {
        CHECK_INT((l->d[0] << 8) | l->d[1], 0x000F);
        CHECK_INT((l->d[11] << 8) | l->d[12], (int)mlen + 2);
        CHECK_INT(l->d[14], 0xFF);
    }
    CHECK((l = set_data(3)) != NULL && sw(l) == 0x9000);
    CHECK((l = set_data(4)) != NULL && sw(l) == 0x9000 && l->n == 2 + 2);
    if (l) CHECK_INT((l->d[0] << 8) | l->d[1], (int)mlen);
    CHECK((l = set_data(5)) != NULL && sw(l) == 0x9000 && l->n == mlen + 2);
    if (l) CHECK_INT(memcmp(l->d, mem + off, mlen), 0);
    CHECK((l = set_data(6)) != NULL && (sw(l) == 0x6A82 || sw(l) == 0x6982));
    CHECK((l = set_data(7)) != NULL && sw(l) == 0x6A82);

    nfc_ndef_rec_t rec;
    if ((l = set_data(5)) != NULL) {
        CHECK_INT(nfc_ndef_parse(l->d, mlen, &rec, 1), 1);
        CHECK_INT(rec.kind, NFC_NDEF_URI);
        CHECK_STR(rec.text, "https://duneos.dev/nfc");
    }

    int aborts = s_chip.aborts;
    cancel = 1;
    CHECK_INT(nfc_emu_step(&s_emu), NFC_EMU_DONE);
    CHECK_INT(s_chip.aborts, aborts + 1);
    CHECK_INT(nfc_emu_step(&s_emu), NFC_EMU_DONE);
}

static void test_idle_waits(void)
{
    load("ntag215_ndef_url.nfc");
    memset(&s_chip, 0, sizeof(s_chip));
    pn532_transport_t tp = { chip_write, chip_read, chip_delay, &s_chip };
    pn532_init(&s_nfc, &tp);
    volatile int cancel = 0;
    CHECK_INT(nfc_emu_init(&s_emu, &s_nfc, &s_dev, NULL, &cancel), 0);
    for (int i = 0; i < 20; i++) CHECK_INT(nfc_emu_step(&s_emu), NFC_EMU_MORE);
    CHECK_INT(s_chip.inits, 1);
    CHECK_INT(s_emu.apdus, 0);
    cancel = 1;
    CHECK_INT(nfc_emu_step(&s_emu), NFC_EMU_DONE);
    CHECK(s_chip.aborts >= 1);
}

static void test_refusals(void)
{
    memset(&s_chip, 0, sizeof(s_chip));
    pn532_transport_t tp = { chip_write, chip_read, chip_delay, &s_chip };
    pn532_init(&s_nfc, &tp);

    nfc_dev_init(&s_dev, NFC_TYPE_CLASSIC_1K);
    CHECK_INT(nfc_emu_init(&s_emu, &s_nfc, &s_dev, NULL, NULL), -ENOTSUP);

    load("mf_classic_1k.nfc");
    CHECK_INT(nfc_emu_init(&s_emu, &s_nfc, &s_dev, NULL, NULL), -ENOTSUP);

    load("ntag215.nfc");
    s_dev.u.ul.data[16] = 0xFE;           /* a terminator before any message */
    CHECK_INT(nfc_emu_init(&s_emu, &s_nfc, &s_dev, NULL, NULL), -ENOTSUP);

    nfc_t4_t t;
    uint8_t out[2 + NFC_T4_MLE];
    load("ntag215_ndef_url.nfc");
    CHECK_INT(nfc_t4_init(&t, &s_dev), 0);
    const uint8_t read_no_select[] = { 0x00, 0xB0, 0x00, 0x00, 0x02 };
    CHECK_INT(nfc_t4_apdu(&t, read_no_select, sizeof(read_no_select), out, sizeof(out)), 2);
    CHECK_INT((out[0] << 8) | out[1], 0x6A82);
    const uint8_t odd_ins[] = { 0x00, 0x20, 0x00, 0x00 };
    CHECK_INT(nfc_t4_apdu(&t, odd_ins, sizeof(odd_ins), out, sizeof(out)), 2);
    CHECK_INT((out[0] << 8) | out[1], 0x6D00);
    CHECK_INT(nfc_t4_apdu(&t, odd_ins, sizeof(odd_ins), out, 4), -ENOBUFS);
}

int main(void)
{
    test_ndef_url();
    test_idle_waits();
    test_refusals();
    return t_report("test_nfc_emulate");
}
