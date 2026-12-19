/*
 * test_nfc_read — the read state machine of sdk/nfc/nfc_reader.c against a
 * fake PN532 that frames its answers the way the chip does (I2C status byte,
 * ACK, D5 frame) and runs a card model behind InDataExchange and
 * InCommunicateThru. A command is logged the moment the fake decodes it, so
 * the same log answers "what did the reader put on the bus".
 */

#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "duneos/nfc_dict.h"
#include "duneos/nfc_file.h"
#include "duneos/nfc_reader.h"
#include "tassert.h"

#define MAX_LOG    8192
#define MAX_QUEUE  8
#define LOG_DATA   16

typedef struct {
    uint8_t cmd;
    uint8_t n;
    uint8_t d[LOG_DATA];
} log_t;

typedef struct {
    enum { C_CLASSIC = 1, C_UL, C_ISO4 } kind;
    uint8_t  uid[10];
    uint8_t  uid_len;
    uint16_t atqa;
    uint8_t  sak;
    uint8_t  ats[40];
    uint8_t  ats_len;
    /* Ultralight / NTAG */
    int      total;
    uint8_t  pages[NFC_UL_PAGES_MAX][4];
    int      auth0;
    uint8_t  pwd[4], pack[2];
    int      has_version;
    uint8_t  version[8];
    int      has_sig;
    uint8_t  sig[32];
    uint32_t cnt[3];
    int      cnt_ok[3];
    int      is_ulc;
    /* Classic */
    uint8_t  blk[64][16];
    uint8_t  ka[16][6], kb[16][6];
    /* ISO14443-4 */
    int      desfire;
    /* run state */
    int      selected;
    int      authed_sector;
    int      ul_authed;
} card_t;

typedef struct {
    card_t  *card;
    log_t    log[MAX_LOG];
    int      n_log;
    int      aborts;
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

static void nak(chip_t *c, uint8_t code)
{
    card_t *k = c->card;
    k->selected = 0;
    k->ul_authed = 0;
    k->authed_sector = -1;
    answer(c, code, 0x01, NULL, 0);
}

static int sector_of(int b) { return b / 4; }

static int keyb_readable(const uint8_t *t)
{
    uint8_t c1 = (t[7] >> 7) & 1, c2 = (t[8] >> 3) & 1, c3 = (t[8] >> 7) & 1;
    return (!c1 && !c2 && !c3) || (!c1 && c2 && !c3) || (!c1 && !c2 && c3);
}

static void tag_ul(chip_t *c, const uint8_t *d, size_t n)
{
    card_t *k = c->card;
    uint8_t out[40];
    if (!k->selected) { answer(c, 0x43, 0x01, NULL, 0); return; }
    switch (d[0]) {
    case 0x60:
        if (k->has_version) { answer(c, 0x43, 0, k->version, 8); return; }
        break;
    case 0x1A:
        if (k->is_ulc) { out[0] = 0xAF; memset(out + 1, 0x5A, 8); answer(c, 0x43, 0, out, 9); return; }
        break;
    case 0x3C:
        if (k->has_sig) { answer(c, 0x43, 0, k->sig, 32); return; }
        break;
    case 0x39:
        if (n >= 2 && d[1] < 3 && k->cnt_ok[d[1]]) {
            out[0] = (uint8_t)k->cnt[d[1]];
            out[1] = (uint8_t)(k->cnt[d[1]] >> 8);
            out[2] = (uint8_t)(k->cnt[d[1]] >> 16);
            answer(c, 0x43, 0, out, 3);
            return;
        }
        break;
    case 0x1B:
        if (n == 5 && memcmp(d + 1, k->pwd, 4) == 0) {
            k->ul_authed = 1;
            answer(c, 0x43, 0, k->pack, 2);
            return;
        }
        break;
    case 0x30:
        if (n == 2 && d[1] + 4 <= k->total && (k->ul_authed || d[1] < k->auth0)) {
            memcpy(out, k->pages[d[1]], 16);
            answer(c, 0x43, 0, out, 16);
            return;
        }
        break;
    default:
        break;
    }
    nak(c, 0x43);
}

static void tag_classic(chip_t *c, const uint8_t *d, size_t n)
{
    card_t *k = c->card;
    if (!k->selected) { answer(c, 0x41, 0x01, NULL, 0); return; }
    if ((d[0] == 0x60 || d[0] == 0x61) && n == 12) {
        int s = sector_of(d[1]);
        const uint8_t *key = d[0] == 0x60 ? k->ka[s] : k->kb[s];
        if (memcmp(d + 2, key, 6) == 0 && memcmp(d + 8, k->uid, 4) == 0) {
            k->authed_sector = s;
            answer(c, 0x41, 0, NULL, 0);
        } else {
            k->selected = 0;
            k->authed_sector = -1;
            answer(c, 0x41, 0x14, NULL, 0);
        }
        return;
    }
    if (d[0] == 0x30 && n == 2 && d[1] < 64 && k->authed_sector == sector_of(d[1])) {
        uint8_t out[16];
        memcpy(out, k->blk[d[1]], 16);
        if (d[1] % 4 == 3) {
            memset(out, 0, 6);
            if (!keyb_readable(out)) memset(out + 10, 0, 6);
        }
        answer(c, 0x41, 0, out, 16);
        return;
    }
    nak(c, 0x41);
}

static void tag_iso4(chip_t *c, const uint8_t *d, size_t n)
{
    static const uint8_t sw_6d00[] = { 0x6D, 0x00 };
    uint8_t out[16];
    (void)n;
    if (!c->card->desfire) { answer(c, 0x41, 0, sw_6d00, 2); return; }
    if (d[0] == 0x90 && d[1] == 0x60) {
        memset(out, 0x11, 7); out[7] = 0x91; out[8] = 0xAF;
        c->card->authed_sector = 1;
        answer(c, 0x41, 0, out, 9);
    } else if (d[0] == 0x90 && d[1] == 0xAF) {
        int second = c->card->authed_sector++ == 1;
        size_t len = second ? 7 : 14;
        memset(out, 0x22, len);
        out[len] = 0x91; out[len + 1] = second ? 0xAF : 0x00;
        answer(c, 0x41, 0, out, len + 2);
    } else if (d[0] == 0x90 && d[1] == 0x6E) {
        static const uint8_t fm[] = { 0x00, 0x10, 0x00, 0x91, 0x00 };
        answer(c, 0x41, 0, fm, sizeof(fm));
    } else if (d[0] == 0x90 && d[1] == 0x6A) {
        static const uint8_t ids[] = { 0x01, 0x00, 0x00, 0x02, 0x00, 0x00, 0x91, 0x00 };
        answer(c, 0x41, 0, ids, sizeof(ids));
    } else {
        answer(c, 0x41, 0, sw_6d00, 2);
    }
}

static void list_answer(chip_t *c, const uint8_t *init, size_t init_n)
{
    card_t *k = c->card;
    uint8_t pd[80];
    if (init_n && (init_n != k->uid_len || memcmp(init, k->uid, init_n) != 0)) {
        pd[0] = 0x4B; pd[1] = 0x00;
        q_resp(c, pd, 2);
        return;
    }
    k->selected = 1;
    k->ul_authed = 0;
    k->authed_sector = -1;
    size_t i = 0;
    pd[i++] = 0x4B; pd[i++] = 0x01; pd[i++] = 0x01;
    pd[i++] = (uint8_t)(k->atqa >> 8); pd[i++] = (uint8_t)k->atqa;
    pd[i++] = k->sak;
    pd[i++] = k->uid_len;
    memcpy(pd + i, k->uid, k->uid_len);
    i += k->uid_len;
    if (k->ats_len) { memcpy(pd + i, k->ats, k->ats_len); i += k->ats_len; }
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
    }
    q_push(c, (const uint8_t[]){ 0x00, 0x00, 0xFF, 0x00, 0xFF, 0x00 }, 6);
    switch (cmd) {
    case 0x4A:
        list_answer(c, d + 2, dlen > 2 ? (size_t)dlen - 2 : 0);
        break;
    case 0x52: {
        c->card->selected = 0;
        uint8_t pd[2] = { 0x53, 0x00 };
        q_resp(c, pd, 2);
        break;
    }
    case 0x40:
        if (c->card->kind == C_CLASSIC) tag_classic(c, d + 1, (size_t)dlen - 1);
        else tag_iso4(c, d + 1, (size_t)dlen - 1);
        break;
    case 0x42:
        tag_ul(c, d, dlen);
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

/* ----- key source ------------------------------------------------------------- */

typedef struct {
    uint8_t k[32][NFC_KEY_LEN];
    int     n, i;
} keys_t;

static void keys_rewind(void *ctx) { ((keys_t *)ctx)->i = 0; }

static int keys_next(void *ctx, uint8_t key[NFC_KEY_LEN])
{
    keys_t *s = ctx;
    if (s->i >= s->n) return 0;
    memcpy(key, s->k[s->i++], NFC_KEY_LEN);
    return 1;
}

static void keys_defaults(keys_t *s)
{
    memset(s, 0, sizeof(*s));
    for (int i = 0; i < NFC_DICT_DEFAULT_COUNT; i++)
        memcpy(s->k[s->n++], nfc_dict_defaults[i], NFC_KEY_LEN);
}

/* ----- cards -------------------------------------------------------------------- */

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

static nfc_dev_t s_fix, s_out;

static void card_from_fixture(card_t *k, const char *name)
{
    char path[96];
    size_t n;
    snprintf(path, sizeof(path), "fixtures/nfc/%s", name);
    char *text = slurp(path, &n);
    if (nfc_file_parse(text, n, &s_fix) != 0) { fprintf(stderr, "bad fixture\n"); exit(2); }
    free(text);
    memset(k, 0, sizeof(*k));
    k->kind = C_UL;
    k->uid_len = s_fix.uid_len;
    memcpy(k->uid, s_fix.uid, s_fix.uid_len);
    k->atqa = s_fix.atqa;
    k->sak = s_fix.sak;
    k->total = s_fix.u.ul.pages_total;
    memcpy(k->pages, s_fix.u.ul.data, (size_t)s_fix.u.ul.pages_read * 4);
    k->auth0 = k->total;
    k->has_version = s_fix.has_version;
    memcpy(k->version, s_fix.u.ul.version, 8);
    k->has_sig = s_fix.has_sig;
    memcpy(k->sig, s_fix.u.ul.sig, 32);
    for (int i = 0; i < 3; i++) k->cnt[i] = s_fix.u.ul.counter[i];
    k->cnt_ok[2] = 1;
    k->selected = 1;
    k->authed_sector = -1;
}

static void classic_card(card_t *k)
{
    memset(k, 0, sizeof(*k));
    k->kind = C_CLASSIC;
    k->uid_len = 4;
    memcpy(k->uid, (uint8_t[]){ 0x5C, 0xB1, 0x5C, 0x1A }, 4);
    k->atqa = 0x0004;
    k->sak = 0x08;
    for (int b = 0; b < 64; b++)
        for (int i = 0; i < 16; i++) k->blk[b][i] = (uint8_t)(b * 16 + i);
    memcpy(k->blk[0], k->uid, 4);
    k->blk[0][4] = 0xAB;
    for (int s = 0; s < 16; s++) {
        memset(k->ka[s], 0xFF, 6);
        memset(k->kb[s], 0xFF, 6);
    }
    k->selected = 1;
    k->authed_sector = -1;
}

static void set_sector_keys(card_t *k, int s, const uint8_t *key)
{
    memcpy(k->ka[s], key, 6);
    memcpy(k->kb[s], key, 6);
}

static void finish_trailers(card_t *k)
{
    static const uint8_t access[4] = { 0xFF, 0x07, 0x80, 0x69 };
    for (int s = 0; s < 16; s++) {
        uint8_t *t = k->blk[s * 4 + 3];
        memcpy(t, k->ka[s], 6);
        memcpy(t + 6, access, 4);
        memcpy(t + 10, k->kb[s], 6);
    }
}

static pn532_target_t target_of(const card_t *k)
{
    pn532_target_t t;
    memset(&t, 0, sizeof(t));
    t.tg = 1;
    t.atqa = k->atqa;
    t.sak = k->sak;
    t.uid_len = k->uid_len;
    memcpy(t.uid, k->uid, k->uid_len);
    t.ats_len = k->ats_len;
    memcpy(t.ats, k->ats, k->ats_len);
    return t;
}

static chip_t s_chip;
static pn532_t s_nfc;
static nfc_reader_t s_rd;

static int run(card_t *k, const nfc_read_cfg_t *cfg, int max_steps)
{
    memset(&s_chip, 0, sizeof(s_chip));
    s_chip.card = k;
    pn532_transport_t tp = { chip_write, chip_read, chip_delay, &s_chip };
    pn532_init(&s_nfc, &tp);
    pn532_target_t t = target_of(k);
    if (nfc_read_init(&s_rd, &s_nfc, &s_out, &t, cfg) != 0) return -1;
    int steps = 0, rc;
    while ((rc = nfc_read_step(&s_rd)) == NFC_READ_MORE && steps < max_steps) steps++;
    return rc == NFC_READ_DONE ? steps : -2;
}

/* ----- AC12: the log of a run never modifies a tag ----------------------------- */

static int modifies(uint8_t op)
{
    return op == 0xA0 || op == 0xA2 || op == 0xA8 || op == 0xB0 || op == 0xC0
        || op == 0xC1 || op == 0xC2 || op == 0x40 || op == 0x43;
}

static void check_read_only(const char *what)
{
    int bad = 0;
    for (int i = 0; i < s_chip.n_log; i++) {
        const log_t *l = &s_chip.log[i];
        if (l->cmd == 0x08) bad++;
        if (l->cmd == 0x40 && l->n > 1 && modifies(l->d[1])) bad++;
        if (l->cmd == 0x42 && l->n > 0 && modifies(l->d[0])) bad++;
    }
    t_run++;
    if (bad) { t_fail++; fprintf(stderr, "  FAIL %s: %d tag-modifying exchanges\n", what, bad); }
}

static int count_cmd(uint8_t cmd, uint8_t first)
{
    int n = 0;
    for (int i = 0; i < s_chip.n_log; i++) {
        const log_t *l = &s_chip.log[i];
        if (l->cmd != cmd) continue;
        uint8_t op = cmd == 0x40 ? l->d[1] : l->d[0];
        if (first == 0xFF || op == first) n++;
    }
    return n;
}

typedef struct { char *b; size_t n, cap; } buf_t;

static int buf_write(void *ctx, const char *s, size_t n)
{
    buf_t *b = ctx;
    if (b->n + n > b->cap) { b->cap = (b->n + n) * 2; b->b = realloc(b->b, b->cap); }
    memcpy(b->b + b->n, s, n);
    b->n += n;
    return 0;
}

static void expect_fixture(const char *name)
{
    char path[96];
    size_t n;
    snprintf(path, sizeof(path), "fixtures/nfc/%s", name);
    char *text = slurp(path, &n);
    buf_t b = { 0 };
    CHECK_INT(nfc_file_serialize(&s_out, buf_write, &b), 0);
    t_run++;
    if (b.n != n || memcmp(b.b, text, n) != 0) {
        t_fail++;
        fprintf(stderr, "  FAIL model of %s differs from the fixture\n", name);
    }
    free(b.b);
    free(text);
}

/* ----- scenarios --------------------------------------------------------------- */

static void test_ntag215(void)
{
    static card_t k;
    card_from_fixture(&k, "ntag215.nfc");
    nfc_read_cfg_t cfg = { 0 };
    CHECK(run(&k, &cfg, 1000) > 0);
    CHECK(!nfc_read_is_partial(&s_rd));
    CHECK_INT(s_out.u.ul.pages_read, 135);
    expect_fixture("ntag215.nfc");
    check_read_only("ntag215");
    CHECK_INT(count_cmd(0x42, 0x1B), 0);
}

static void test_ntag213_locked(void)
{
    static card_t k;
    card_from_fixture(&k, "ntag213_pwd_partial.nfc");
    for (int p = 16; p < 45; p++) memset(k.pages[p], 0x40 + p, 4);
    k.total = 45;
    k.auth0 = 16;
    memcpy(k.pwd, (uint8_t[]){ 0x11, 0x22, 0x33, 0x44 }, 4);
    memcpy(k.pack, (uint8_t[]){ 0x80, 0x80 }, 2);
    nfc_read_cfg_t cfg = { 0 };

    CHECK(run(&k, &cfg, 1000) > 0);
    CHECK_INT(s_out.u.ul.pages_read, 16);
    CHECK(nfc_read_is_partial(&s_rd));
    CHECK_INT(count_cmd(0x42, 0x1B), 1);
    for (int i = 0; i < s_chip.n_log; i++) {
        const log_t *l = &s_chip.log[i];
        if (l->cmd == 0x42 && l->d[0] == 0x1B) CHECK(memcmp(l->d + 1, "\xFF\xFF\xFF\xFF", 4) == 0);
    }
    expect_fixture("ntag213_pwd_partial.nfc");
    check_read_only("ntag213 locked");

    static const uint8_t pwd[4] = { 0x11, 0x22, 0x33, 0x44 };
    cfg.ul_pwd = pwd;
    k.selected = 1;
    k.ul_authed = 0;
    CHECK(run(&k, &cfg, 1000) > 0);
    CHECK_INT(s_out.u.ul.pages_read, 45);
    CHECK(!nfc_read_is_partial(&s_rd));
    CHECK_INT(count_cmd(0x42, 0x1B), 1);
    CHECK(memcmp(s_out.u.ul.data + 43 * 4, pwd, 4) == 0);
    CHECK_INT(s_out.u.ul.data[44 * 4], 0x80);
    CHECK_INT(s_out.u.ul.data[44 * 4 + 1], 0x80);
    CHECK_INT(s_out.u.ul.data[44 * 4 + 2], 0);
    CHECK_INT(memcmp(s_out.u.ul.data + 16 * 4, k.pages[16], 4), 0);
    check_read_only("ntag213 pwd");
}

static void test_ultralight_plain(void)
{
    static card_t k;
    card_from_fixture(&k, "ultralight.nfc");
    k.has_version = 0;
    k.has_sig = 0;
    nfc_read_cfg_t cfg = { 0 };
    CHECK(run(&k, &cfg, 1000) > 0);
    CHECK_INT(s_out.type, NFC_TYPE_UL);
    CHECK_INT(s_out.u.ul.pages_read, 16);
    expect_fixture("ultralight.nfc");

    k.is_ulc = 1;
    k.total = 48;
    k.auth0 = 48;
    k.selected = 1;
    CHECK(run(&k, &cfg, 1000) > 0);
    CHECK_INT(s_out.u.ul.pages_total, 48);
}

static void test_classic(void)
{
    static card_t k;
    static const uint8_t user_key[6] = { 0x11, 0x22, 0x33, 0x44, 0x55, 0x66 };
    static keys_t keys;
    classic_card(&k);
    set_sector_keys(&k, 14, user_key);
    set_sector_keys(&k, 15, user_key);
    finish_trailers(&k);

    keys_defaults(&keys);
    memcpy(keys.k[keys.n++], user_key, 6);
    nfc_read_cfg_t cfg = { .keys = { keys_rewind, keys_next, &keys } };

    CHECK(run(&k, &cfg, 100000) > 0);
    CHECK(!nfc_read_is_partial(&s_rd));
    CHECK_INT(s_out.type, NFC_TYPE_CLASSIC_1K);
    CHECK_INT(s_rd.sectors_open, 16);
    int same = 1;
    for (int b = 0; b < 64; b++) {
        if (!nfc_classic_block_known(&s_out, b)) same = 0;
        if (memcmp(s_out.u.cl.data + b * 16, k.blk[b], 16) != 0) same = 0;
    }
    CHECK(same);
    check_read_only("classic 1k");

    /* Authentication order: every key A attempt on sector 15 starts with the
     * keys already found (FFFFFFFFFFFF, then the user key), not the defaults. */
    int tried = 0;
    uint8_t seq[4][6];
    for (int i = 0; i < s_chip.n_log; i++) {
        const log_t *l = &s_chip.log[i];
        if (l->cmd == 0x40 && l->d[1] == 0x60 && l->d[2] == 60 && tried < 4) {
            memcpy(seq[tried++], l->d + 3, 6);
        }
    }
    CHECK_INT(tried, 2);
    CHECK(memcmp(seq[0], "\xFF\xFF\xFF\xFF\xFF\xFF", 6) == 0);
    CHECK(memcmp(seq[1], user_key, 6) == 0);

    /* Every attempt that follows a failed one is preceded by a re-selection. */
    int need_list = 0, ok = 1, failed_auths = 0;
    for (int i = 0; i < s_chip.n_log; i++) {
        const log_t *l = &s_chip.log[i];
        if (l->cmd == 0x4A) need_list = 0;
        if (l->cmd == 0x40 && (l->d[1] == 0x60 || l->d[1] == 0x61)) {
            if (need_list) ok = 0;
            const uint8_t *key = l->d[1] == 0x60 ? k.ka[l->d[2] / 4] : k.kb[l->d[2] / 4];
            if (memcmp(l->d + 3, key, 6) != 0) { need_list = 1; failed_auths++; }
        }
    }
    CHECK(ok);
    CHECK(failed_auths >= 2);
}

static void test_classic_unreadable_sector(void)
{
    static card_t k;
    static keys_t keys;
    static const uint8_t secret[6] = { 0x99, 0x98, 0x97, 0x96, 0x95, 0x94 };
    classic_card(&k);
    set_sector_keys(&k, 5, secret);
    finish_trailers(&k);
    keys_defaults(&keys);
    nfc_read_cfg_t cfg = { .keys = { keys_rewind, keys_next, &keys } };

    CHECK(run(&k, &cfg, 100000) > 0);
    CHECK(nfc_read_is_partial(&s_rd));
    CHECK_INT(s_rd.sectors_open, 15);
    for (int b = 20; b < 24; b++) CHECK(!nfc_classic_block_known(&s_out, b));
    CHECK(nfc_classic_block_known(&s_out, 19));
    CHECK(nfc_classic_block_known(&s_out, 24));

    buf_t out = { 0 };
    CHECK_INT(nfc_file_serialize(&s_out, buf_write, &out), 0);
    buf_write(&out, "", 1);
    CHECK(strstr(out.b, "Block 20: ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ?? ??\n") != NULL);
    free(out.b);
    check_read_only("classic partial");
}

static volatile int s_cancel;

static void test_cancel(void)
{
    static card_t k;
    static keys_t keys;
    static const uint8_t secret[6] = { 0x99, 0x98, 0x97, 0x96, 0x95, 0x94 };
    classic_card(&k);
    set_sector_keys(&k, 3, secret);
    finish_trailers(&k);
    keys_defaults(&keys);
    s_cancel = 0;
    nfc_read_cfg_t cfg = { .keys = { keys_rewind, keys_next, &keys }, .cancel = &s_cancel };

    memset(&s_chip, 0, sizeof(s_chip));
    s_chip.card = &k;
    pn532_transport_t tp = { chip_write, chip_read, chip_delay, &s_chip };
    pn532_init(&s_nfc, &tp);
    pn532_target_t t = target_of(&k);
    CHECK_INT(nfc_read_init(&s_rd, &s_nfc, &s_out, &t, &cfg), 0);

    int guard = 0;
    while (s_rd.sector < 3 || s_rd.key_b == 0) {
        CHECK_INT(nfc_read_step(&s_rd), NFC_READ_MORE);
        if (++guard > 100000) break;
    }
    for (int i = 0; i < 6; i++) nfc_read_step(&s_rd);

    int before = s_chip.n_log;
    int aborts = s_chip.aborts;
    s_cancel = 1;
    CHECK_INT(nfc_read_step(&s_rd), NFC_READ_DONE);
    CHECK(s_chip.n_log - before <= 1);
    CHECK_INT(s_chip.aborts, aborts + 1);
    CHECK_INT(s_chip.log[s_chip.n_log - 1].cmd, 0x52);
    CHECK(s_rd.cancelled);
    CHECK(nfc_read_is_partial(&s_rd));
    CHECK_INT(nfc_read_step(&s_rd), NFC_READ_DONE);
    CHECK_INT(s_chip.n_log - before <= 1, 1);

    buf_t out = { 0 };
    CHECK_INT(nfc_file_serialize(&s_out, buf_write, &out), 0);
    CHECK(out.n > 1000);
    free(out.b);
    CHECK(nfc_classic_block_known(&s_out, 0));
    CHECK(!nfc_classic_block_known(&s_out, 40));
    s_cancel = 0;
}

static void test_iso4(void)
{
    static card_t k;
    memset(&k, 0, sizeof(k));
    k.kind = C_ISO4;
    k.uid_len = 4;
    memcpy(k.uid, (uint8_t[]){ 0x08, 0x5C, 0xB1, 0x5C }, 4);
    k.atqa = 0x0344;
    k.sak = 0x20;
    memcpy(k.ats, (uint8_t[]){ 0x06, 0x75, 0x77, 0x81, 0x02, 0x80 }, 6);
    k.ats_len = 6;
    k.selected = 1;
    nfc_read_cfg_t cfg = { 0 };
    CHECK(run(&k, &cfg, 100) > 0);
    CHECK_INT(s_out.type, NFC_TYPE_ISO4A);
    CHECK(!s_rd.desfire.valid);
    expect_fixture("iso14443_4a.nfc");
    check_read_only("iso4");

    k.desfire = 1;
    CHECK(run(&k, &cfg, 100) > 0);
    CHECK(s_rd.desfire.valid);
    CHECK(s_rd.desfire.have_free);
    CHECK_INT(s_rd.desfire.free_bytes, 0x1000);
    CHECK_INT(s_rd.desfire.app_count, 2);
    CHECK_INT(s_rd.desfire.apps[1][0], 0x02);
    CHECK_INT(s_out.type, NFC_TYPE_ISO4A);
}

static void test_refusals(void)
{
    static card_t k;
    classic_card(&k);
    pn532_target_t t = target_of(&k);
    nfc_read_cfg_t cfg = { 0 };
    memset(&s_chip, 0, sizeof(s_chip));
    s_chip.card = &k;
    pn532_transport_t tp = { chip_write, chip_read, chip_delay, &s_chip };
    pn532_init(&s_nfc, &tp);
    t.kind = PN532_TARGET_FELICA;
    CHECK_INT(nfc_read_init(&s_rd, &s_nfc, &s_out, &t, &cfg), -ENOTSUP);
    CHECK_INT(nfc_read_init(NULL, &s_nfc, &s_out, &t, &cfg), -EINVAL);
}

int main(void)
{
    test_ntag215();
    test_ntag213_locked();
    test_ultralight_plain();
    test_classic();
    test_classic_unreadable_sector();
    test_cancel();
    test_iso4();
    test_refusals();
    return t_report("test_nfc_read");
}
