/*
 * nfc_reader — see <duneos/nfc_reader.h>.
 *
 * References: NXP NTAG213/215/216 and MF0ULx1 data sheets (READ 30h,
 * GET_VERSION 60h, PWD_AUTH 1Bh, READ_SIG 3Ch, READ_CNT 39h), MF1S50yyX
 * (authentication 60h/61h, READ 30h), NXP MF3ICDx21_41_81 (DESFire native
 * commands wrapped in ISO 7816-4).
 */

#include "duneos/nfc_reader.h"

#include <errno.h>
#include <string.h>

enum {
    P_START = 0,
    P_UL_VERSION,
    P_UL_ULC,
    P_UL_PAGES,
    P_UL_PWD,
    P_UL_SIG,
    P_UL_CNT,
    P_CL_AUTH,
    P_CL_READ,
    P_DF,
    P_FINISH,
    P_DONE,
};

#define RELIST_SLICE_MS 100u
#define RELIST_SLICES   5

#define UL_READ         0x30
#define UL_GET_VERSION  0x60
#define UL_PWD_AUTH     0x1B
#define UL_READ_SIG     0x3C
#define UL_READ_CNT     0x39
#define UL_C_AUTH       0x1A
#define CL_AUTH_A       0x60
#define CL_AUTH_B       0x61
#define CL_READ         0x30

#define ULC_PAGES       48

int nfc_read_init(nfc_reader_t *r, pn532_t *nfc, nfc_dev_t *dev,
                  const pn532_target_t *t, const nfc_read_cfg_t *cfg)
{
    if (!r || !nfc || !dev || !t || !cfg) return -EINVAL;
    if (t->kind != PN532_TARGET_A) return -ENOTSUP;
    memset(r, 0, sizeof(*r));
    r->nfc = nfc;
    r->dev = dev;
    r->tgt = *t;
    r->cfg = *cfg;
    r->phase = P_START;

    nfc_type_t type = nfc_card_identify(t->atqa, t->sak);
    if (nfc_type_is_classic(type) && t->uid_len < 4) type = NFC_TYPE_ISO3A;
    nfc_dev_init(dev, type);
    dev->uid_len = t->uid_len;
    memcpy(dev->uid, t->uid, t->uid_len);
    dev->atqa = t->atqa;
    dev->sak = t->sak;
    dev->ats_len = t->ats_len;
    memcpy(dev->ats, t->ats, t->ats_len);
    return 0;
}

static int fatal(nfc_reader_t *r, int rc)
{
    r->phase = P_DONE;
    r->partial = 1;
    pn532_abort(r->nfc);
    return rc;
}

static int is_card_error(int rc)
{
    return rc == -ENXIO;
}

static int reselect(nfc_reader_t *r)
{
    int rc = pn532_list_start_ex(r->nfc, PN532_BRTY_106A, r->tgt.uid, r->tgt.uid_len);
    if (rc < 0) return rc;
    r->exchanges++;
    for (int i = 0; i < RELIST_SLICES; i++) {
        pn532_target_t t;
        rc = pn532_list_poll_ex(r->nfc, PN532_BRTY_106A, &t, RELIST_SLICE_MS);
        if (rc == -ETIMEDOUT) continue;
        if (rc < 0) return rc;
        if (rc == 0) return -ENODEV;
        r->tgt.tg = t.tg;
        return 0;
    }
    pn532_abort(r->nfc);
    return -ENODEV;
}

static int thru(nfc_reader_t *r, const uint8_t *tx, size_t n, uint8_t *rx, size_t cap)
{
    r->exchanges++;
    return pn532_communicate_thru(r->nfc, tx, n, rx, cap);
}

static int exch(nfc_reader_t *r, const uint8_t *tx, size_t n, uint8_t *rx, size_t cap)
{
    r->exchanges++;
    return pn532_data_exchange(r->nfc, r->tgt.tg, tx, n, rx, cap);
}

/* ----- Ultralight / NTAG ------------------------------------------------------ */

static int step_ul_version(nfc_reader_t *r)
{
    static const uint8_t cmd[] = { UL_GET_VERSION };
    uint8_t v[8];
    nfc_dev_t *d = r->dev;
    int rc = thru(r, cmd, sizeof(cmd), v, sizeof(v));
    if (rc == (int)sizeof(v)) {
        nfc_type_t t = nfc_card_from_version(v);
        d->type = t == NFC_TYPE_NONE ? NFC_TYPE_UL : t;
        d->u.ul.pages_total = nfc_ul_pages_total(d->type);
        memcpy(d->u.ul.version, v, sizeof(v));
        d->has_version = 1;
        r->phase = nfc_ul_has_pwd(d->type) ? P_UL_SIG : P_UL_PAGES;
        return NFC_READ_MORE;
    }
    if (rc >= 0 || is_card_error(rc)) {
        d->type = NFC_TYPE_UL;
        d->u.ul.pages_total = nfc_ul_pages_total(NFC_TYPE_UL);
        r->need_reselect = 1;
        r->phase = P_UL_ULC;
        return NFC_READ_MORE;
    }
    return fatal(r, rc);
}

static int step_ul_ulc(nfc_reader_t *r)
{
    static const uint8_t cmd[] = { UL_C_AUTH, 0x00 };
    uint8_t rx[9];
    int rc = thru(r, cmd, sizeof(cmd), rx, sizeof(rx));
    if (rc < 0 && !is_card_error(rc)) return fatal(r, rc);
    if (rc >= 1 && rx[0] == 0xAF) r->dev->u.ul.pages_total = ULC_PAGES;
    r->need_reselect = 1;
    r->phase = P_UL_PAGES;
    return NFC_READ_MORE;
}

static int step_ul_pages(nfc_reader_t *r)
{
    nfc_dev_t *d = r->dev;
    uint16_t total = d->u.ul.pages_total;
    uint16_t p = r->page;
    uint16_t at = p;
    if ((unsigned)at + 4 > total) at = total >= 4 ? (uint16_t)(total - 4) : 0;
    const uint8_t cmd[] = { UL_READ, (uint8_t)at };
    uint8_t rx[16];
    int rc = thru(r, cmd, sizeof(cmd), rx, sizeof(rx));
    if (rc == (int)sizeof(rx)) {
        for (uint16_t i = 0; i < 4; i++) {
            uint16_t pg = (uint16_t)(at + i);
            if (pg >= p && pg < total) memcpy(d->u.ul.data + (size_t)pg * 4, rx + i * 4, 4);
        }
        r->page = (uint16_t)(p + 4);
        d->u.ul.pages_read = r->page < total ? r->page : total;
        if (r->page >= total) r->phase = P_FINISH;
        return NFC_READ_MORE;
    }
    if (rc >= 0 || is_card_error(rc)) {
        r->need_reselect = 1;
        r->partial = 1;
        r->phase = (nfc_ul_has_pwd(d->type) && !r->pwd_tried) ? P_UL_PWD : P_FINISH;
        return NFC_READ_MORE;
    }
    return fatal(r, rc);
}

static int step_ul_pwd(nfc_reader_t *r)
{
    static const uint8_t FACTORY[4] = { 0xFF, 0xFF, 0xFF, 0xFF };
    memcpy(r->pwd, r->cfg.ul_pwd ? r->cfg.ul_pwd : FACTORY, 4);
    r->pwd_tried = 1;
    uint8_t cmd[5] = { UL_PWD_AUTH };
    memcpy(cmd + 1, r->pwd, 4);
    uint8_t pack[2];
    int rc = thru(r, cmd, sizeof(cmd), pack, sizeof(pack));
    if (rc == (int)sizeof(pack)) {
        r->pwd_ok = 1;
        memcpy(r->pack, pack, sizeof(pack));
        r->partial = 0;
        r->phase = P_UL_PAGES;
        return NFC_READ_MORE;
    }
    if (rc >= 0 || is_card_error(rc)) {
        if (r->dev->u.ul.failed_auth < 255) r->dev->u.ul.failed_auth++;
        r->need_reselect = 1;
        r->phase = P_FINISH;
        return NFC_READ_MORE;
    }
    return fatal(r, rc);
}

static int step_ul_sig(nfc_reader_t *r)
{
    static const uint8_t cmd[] = { UL_READ_SIG, 0x00 };
    nfc_dev_t *d = r->dev;
    int rc = thru(r, cmd, sizeof(cmd), d->u.ul.sig, sizeof(d->u.ul.sig));
    if (rc == (int)sizeof(d->u.ul.sig)) d->has_sig = 1;
    else if (rc >= 0 || is_card_error(rc)) r->need_reselect = 1;
    else return fatal(r, rc);
    r->counter_idx = d->type == NFC_TYPE_UL11 || d->type == NFC_TYPE_UL21 ? 0 : 2;
    r->phase = P_UL_CNT;
    return NFC_READ_MORE;
}

static int step_ul_cnt(nfc_reader_t *r)
{
    nfc_dev_t *d = r->dev;
    uint8_t idx = r->counter_idx;
    const uint8_t cmd[] = { UL_READ_CNT, idx };
    uint8_t rx[3];
    int rc = thru(r, cmd, sizeof(cmd), rx, sizeof(rx));
    if (rc == (int)sizeof(rx))
        d->u.ul.counter[idx] = (uint32_t)rx[0] | (uint32_t)rx[1] << 8 | (uint32_t)rx[2] << 16;
    else if (rc >= 0 || is_card_error(rc)) r->need_reselect = 1;
    else return fatal(r, rc);
    r->counter_idx++;
    if (r->counter_idx > 2) r->phase = P_UL_PAGES;
    return NFC_READ_MORE;
}

/* ----- MIFARE Classic -------------------------------------------------------- */

static int in_found(const nfc_reader_t *r, const uint8_t *key)
{
    for (unsigned i = 0; i < r->found_n; i++)
        if (memcmp(r->found[i], key, NFC_KEY_LEN) == 0) return 1;
    return 0;
}

/* Found keys first, then the dictionary without those already tried. */
static int next_candidate(nfc_reader_t *r, uint8_t *key)
{
    if (!r->in_dict) {
        if (r->found_idx < r->found_n) {
            memcpy(key, r->found[r->found_idx++], NFC_KEY_LEN);
            return 1;
        }
        r->in_dict = 1;
        if (r->cfg.keys.rewind) r->cfg.keys.rewind(r->cfg.keys.ctx);
    }
    if (!r->cfg.keys.next) return 0;
    while (r->cfg.keys.next(r->cfg.keys.ctx, key) == 1)
        if (!in_found(r, key)) return 1;
    return 0;
}

static void remember_key(nfc_reader_t *r, const uint8_t *key)
{
    if (in_found(r, key)) return;
    if (r->found_n < NFC_FOUND_KEYS_MAX) memcpy(r->found[r->found_n++], key, NFC_KEY_LEN);
}

static void sector_done(nfc_reader_t *r, int opened)
{
    if (opened) r->sectors_open++;
    r->sector++;
    r->block = -1;
    r->key_b = 0;
    r->key_have = 0;
    r->found_idx = 0;
    r->in_dict = 0;
    r->phase = r->sector >= nfc_classic_sectors(r->dev->type) ? P_FINISH : P_CL_AUTH;
}

static int step_cl_auth(nfc_reader_t *r)
{
    nfc_dev_t *d = r->dev;
    if (r->block < 0) r->block = (int16_t)nfc_classic_first_block(r->sector);

    uint8_t cand[NFC_KEY_LEN];
    const uint8_t *key = r->key;
    if (!r->key_have) {
        while (!next_candidate(r, cand)) {
            if (r->key_b) { sector_done(r, 0); return NFC_READ_MORE; }
            r->key_b = 1;
            r->found_idx = 0;
            r->in_dict = 0;
        }
        key = cand;
    }

    uint8_t cmd[2 + NFC_KEY_LEN + 4];
    cmd[0] = r->key_b ? CL_AUTH_B : CL_AUTH_A;
    cmd[1] = (uint8_t)r->block;
    memcpy(cmd + 2, key, NFC_KEY_LEN);
    memcpy(cmd + 2 + NFC_KEY_LEN, d->uid + d->uid_len - 4, 4);
    int rc = exch(r, cmd, sizeof(cmd), NULL, 0);
    if (rc == 0) {
        if (!r->key_have) {
            memcpy(r->key, cand, NFC_KEY_LEN);
            remember_key(r, cand);
            r->key_have = 1;
        }
        r->phase = P_CL_READ;
        return NFC_READ_MORE;
    }
    if (is_card_error(rc)) {
        r->need_reselect = 1;
        if (r->key_have) sector_done(r, 1);
        return NFC_READ_MORE;
    }
    return fatal(r, rc);
}

static void store_trailer(nfc_reader_t *r, int block, const uint8_t *t)
{
    nfc_dev_t *d = r->dev;
    uint16_t mask = 0x03C0;                /* access bits and the user byte */
    memcpy(d->u.cl.data + (size_t)block * NFC_BLOCK_SIZE, t, NFC_BLOCK_SIZE);
    if (!r->key_b) {
        memcpy(d->u.cl.data + (size_t)block * NFC_BLOCK_SIZE, r->key, NFC_KEY_LEN);
        mask |= 0x003F;
    }
    if (r->key_b) {
        memcpy(d->u.cl.data + (size_t)block * NFC_BLOCK_SIZE + 10, r->key, NFC_KEY_LEN);
        mask |= 0xFC00;
    } else if (nfc_trailer_keyb_readable(t)) {
        mask |= 0xFC00;
    }
    d->u.cl.known[block] = mask;
}

static int step_cl_read(nfc_reader_t *r)
{
    nfc_dev_t *d = r->dev;
    int blk = r->block;
    const uint8_t cmd[] = { CL_READ, (uint8_t)blk };
    uint8_t rx[NFC_BLOCK_SIZE];
    int rc = exch(r, cmd, sizeof(cmd), rx, sizeof(rx));
    int trailer = nfc_classic_is_trailer(blk);
    if (rc == NFC_BLOCK_SIZE) {
        if (trailer) store_trailer(r, blk, rx);
        else nfc_classic_set_block(d, blk, rx);
        if (trailer) { sector_done(r, 1); return NFC_READ_MORE; }
        r->block = (int16_t)(blk + 1);
        return NFC_READ_MORE;
    }
    if (rc >= 0 || is_card_error(rc)) {
        if (trailer) { sector_done(r, 1); return NFC_READ_MORE; }
        r->block = (int16_t)(blk + 1);
        r->need_reselect = 1;
        r->phase = P_CL_AUTH;
        return NFC_READ_MORE;
    }
    return fatal(r, rc);
}

/* ----- ISO14443-4A / DESFire --------------------------------------------------- */

static int df_sw_ok(const uint8_t *rx, int rc, uint8_t sw2)
{
    return rc >= 2 && rx[rc - 2] == 0x91 && rx[rc - 1] == sw2;
}

static int step_df(nfc_reader_t *r)
{
    static const uint8_t GET_VERSION[] = { 0x90, 0x60, 0x00, 0x00, 0x00 };
    static const uint8_t MORE[]        = { 0x90, 0xAF, 0x00, 0x00, 0x00 };
    static const uint8_t FREE_MEM[]    = { 0x90, 0x6E, 0x00, 0x00, 0x00 };
    static const uint8_t APP_IDS[]     = { 0x90, 0x6A, 0x00, 0x00, 0x00 };
    nfc_desfire_t *df = &r->desfire;
    uint8_t rx[2 + 3 * NFC_DESFIRE_APPS_MAX + 6];
    int rc = 0;

    switch (r->desfire_step) {
    case 0:
        rc = exch(r, GET_VERSION, sizeof(GET_VERSION), rx, sizeof(rx));
        if (rc == 9 && df_sw_ok(rx, rc, 0xAF)) {
            memcpy(df->version, rx, 7);
            df->valid = 1;
            r->desfire_step = 1;
            return NFC_READ_MORE;
        }
        break;
    case 1:
        rc = exch(r, MORE, sizeof(MORE), rx, sizeof(rx));
        if (df_sw_ok(rx, rc, 0xAF)) { r->desfire_step = 2; return NFC_READ_MORE; }
        break;
    case 2:
        rc = exch(r, MORE, sizeof(MORE), rx, sizeof(rx));
        if (df_sw_ok(rx, rc, 0x00)) { r->desfire_step = 3; return NFC_READ_MORE; }
        break;
    case 3:
        rc = exch(r, FREE_MEM, sizeof(FREE_MEM), rx, sizeof(rx));
        if (rc == 5 && df_sw_ok(rx, rc, 0x00)) {
            df->free_bytes = (uint32_t)rx[0] | (uint32_t)rx[1] << 8 | (uint32_t)rx[2] << 16;
            df->have_free = 1;
        }
        r->desfire_step = 4;
        return NFC_READ_MORE;
    case 4:
        rc = exch(r, APP_IDS, sizeof(APP_IDS), rx, sizeof(rx));
        if (rc >= 2 && df_sw_ok(rx, rc, 0x00)) {
            unsigned n = (unsigned)(rc - 2) / 3;
            if (n > NFC_DESFIRE_APPS_MAX) n = NFC_DESFIRE_APPS_MAX;
            for (unsigned i = 0; i < n; i++) memcpy(df->apps[i], rx + i * 3, 3);
            df->app_count = (uint8_t)n;
        }
        break;
    default:
        break;
    }
    if (rc < 0 && !is_card_error(rc)) return fatal(r, rc);
    r->phase = P_FINISH;
    return NFC_READ_MORE;
}

/* ----- driver ------------------------------------------------------------------ */

static int step_finish(nfc_reader_t *r)
{
    nfc_dev_t *d = r->dev;
    if (nfc_type_is_ul(d->type)) {
        uint16_t total = d->u.ul.pages_total;
        if (r->pwd_ok && d->u.ul.pages_read >= total && total >= 2) {
            uint8_t *pwd = d->u.ul.data + (size_t)(total - 2) * 4;
            memcpy(pwd, r->pwd, 4);
            pwd[4] = r->pack[0];
            pwd[5] = r->pack[1];
            pwd[6] = pwd[7] = 0;
        }
        if (d->u.ul.pages_read < total) r->partial = 1;
    } else if (nfc_type_is_classic(d->type)) {
        if (r->sectors_open < (unsigned)nfc_classic_sectors(d->type)) r->partial = 1;
    }
    pn532_release(r->nfc, 0);
    r->exchanges++;
    r->phase = P_DONE;
    return NFC_READ_DONE;
}

static int step_start(nfc_reader_t *r)
{
    nfc_type_t t = r->dev->type;
    if (nfc_type_is_ul(t)) {
        r->phase = P_UL_VERSION;
    } else if (nfc_type_is_classic(t)) {
        r->sector = 0;
        r->block = -1;
        r->phase = P_CL_AUTH;
    } else if (t == NFC_TYPE_ISO4A) {
        r->phase = P_DF;
    } else {
        r->phase = P_FINISH;
    }
    return NFC_READ_MORE;
}

int nfc_read_step(nfc_reader_t *r)
{
    if (!r) return -EINVAL;
    if (r->phase == P_DONE) return NFC_READ_DONE;

    if (r->cfg.cancel && *r->cfg.cancel) {
        r->cancelled = 1;
        r->partial = 1;
        pn532_abort(r->nfc);
        pn532_release(r->nfc, 0);
        r->phase = P_DONE;
        return NFC_READ_DONE;
    }
    if (r->need_reselect && r->phase != P_FINISH) {
        r->need_reselect = 0;
        int rc = reselect(r);
        if (rc < 0) return fatal(r, rc);
        return NFC_READ_MORE;
    }

    switch (r->phase) {
    case P_START:      return step_start(r);
    case P_UL_VERSION: return step_ul_version(r);
    case P_UL_ULC:     return step_ul_ulc(r);
    case P_UL_PAGES:   return step_ul_pages(r);
    case P_UL_PWD:     return step_ul_pwd(r);
    case P_UL_SIG:     return step_ul_sig(r);
    case P_UL_CNT:     return step_ul_cnt(r);
    case P_CL_AUTH:    return step_cl_auth(r);
    case P_CL_READ:    return step_cl_read(r);
    case P_DF:         return step_df(r);
    case P_FINISH:     return step_finish(r);
    default:           return NFC_READ_DONE;
    }
}

void nfc_read_progress(const nfc_reader_t *r, unsigned *done, unsigned *total)
{
    const nfc_dev_t *d = r->dev;
    if (nfc_type_is_ul(d->type)) {
        *done = d->u.ul.pages_read;
        *total = d->u.ul.pages_total;
    } else if (nfc_type_is_classic(d->type)) {
        *done = r->sectors_open;
        *total = (unsigned)nfc_classic_sectors(d->type);
    } else {
        *done = *total = 0;
    }
}

bool nfc_read_is_partial(const nfc_reader_t *r)
{
    return r->partial != 0;
}
