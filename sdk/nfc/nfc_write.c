/*
 * nfc_write — see <duneos/nfc_write.h>.
 *
 * Reference: the MIFARE Classic command set (AN10833), and the Gen1a backdoor
 * as magic cards implement it: 0x40 as a 7-bit frame, 0x43 as a whole byte,
 * both with the CRC off in the chip and both answered by the 4-bit ACK 0x0A.
 */

#include "duneos/nfc_write.h"

#include <errno.h>
#include <string.h>

#define CL_AUTH_A   0x60
#define CL_AUTH_B   0x61
#define CL_WRITE    0xA0
#define BACKDOOR_1  0x40
#define BACKDOOR_2  0x43
#define MAGIC_ACK   0x0A
#define CRC_BIT     0x80
#define RELIST_SLICES   5
#define RELIST_SLICE_MS 100u

static const uint8_t DEFAULT_KEY[NFC_KEY_LEN] = { 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF };

int nfc_write_check(const nfc_dev_t *src)
{
    if (!src || !nfc_type_is_classic(src->type)) return -EINVAL;
    if (src->uid_len != 4 && src->uid_len != 7) return -EINVAL;
    int nb = nfc_classic_blocks(src->type);
    for (int b = 0; b < nb; b++)
        if (!nfc_classic_block_known(src, b)) return -EINVAL;
    const uint8_t *data = src->u.cl.data;
    if (!nfc_block0_valid(data, src->uid_len)) return -EINVAL;
    if (memcmp(data, src->uid, src->uid_len) != 0) return -EINVAL;
    for (int s = 0; s < nfc_classic_sectors(src->type); s++) {
        int t = nfc_classic_trailer_block(s);
        if (!nfc_trailer_access_valid(data + (size_t)t * NFC_BLOCK_SIZE)) return -EINVAL;
    }
    return 0;
}

static int target_ok(const nfc_dev_t *src, const pn532_target_t *tgt)
{
    if (!tgt || tgt->kind != PN532_TARGET_A) return -EINVAL;
    nfc_type_t held = nfc_card_identify(tgt->atqa, tgt->sak);
    if (!nfc_type_is_classic(held)) return -EINVAL;
    if (nfc_classic_blocks(held) < nfc_classic_blocks(src->type)) return -EINVAL;
    return 0;
}

static int cancelled(const nfc_write_cfg_t *cfg)
{
    return cfg && cfg->cancel && *cfg->cancel;
}

static void progress(const nfc_write_cfg_t *cfg, unsigned done, unsigned total)
{
    if (cfg && cfg->progress) cfg->progress(cfg->ctx, done, total);
}

static int write_block(pn532_t *nfc, uint8_t tg, int blk, const uint8_t *data16)
{
    uint8_t cmd[2 + NFC_BLOCK_SIZE];
    cmd[0] = CL_WRITE;
    cmd[1] = (uint8_t)blk;
    memcpy(cmd + 2, data16, NFC_BLOCK_SIZE);
    int rc = pn532_data_exchange(nfc, tg, cmd, sizeof(cmd), NULL, 0);
    if (rc >= 0) return 0;
    return rc == -ENXIO ? -EIO : rc;
}

/* ----- Gen1a ------------------------------------------------------------------ */

static int magic_step(pn532_t *nfc, uint8_t framing, uint8_t op)
{
    uint8_t rx[4];
    int rc = pn532_write_reg(nfc, PN532_REG_BITFRAMING, framing);
    if (rc < 0) return rc;
    rc = pn532_communicate_thru(nfc, &op, 1, rx, sizeof(rx));
    if (rc < 0) return rc == -ENXIO ? -ENOTSUP : rc;
    if (rc < 1 || (rx[0] & 0x0F) != MAGIC_ACK) return -ENOTSUP;
    return 0;
}

static int gen1a_run(pn532_t *nfc, const nfc_dev_t *src, uint8_t tg,
                     const nfc_write_cfg_t *cfg)
{
    uint8_t tx_mode, rx_mode;
    int rc = pn532_read_reg(nfc, PN532_REG_TXMODE, &tx_mode);
    if (rc < 0) return rc;
    rc = pn532_read_reg(nfc, PN532_REG_RXMODE, &rx_mode);
    if (rc < 0) return rc;

    rc = pn532_write_reg(nfc, PN532_REG_TXMODE, (uint8_t)(tx_mode & ~CRC_BIT));
    if (rc == 0) rc = pn532_write_reg(nfc, PN532_REG_RXMODE, (uint8_t)(rx_mode & ~CRC_BIT));
    if (rc == 0) rc = magic_step(nfc, 0x07, BACKDOOR_1);
    if (rc == 0) rc = magic_step(nfc, 0x00, BACKDOOR_2);

    int r1 = pn532_write_reg(nfc, PN532_REG_BITFRAMING, 0x00);
    int r2 = pn532_write_reg(nfc, PN532_REG_TXMODE, tx_mode);
    int r3 = pn532_write_reg(nfc, PN532_REG_RXMODE, rx_mode);
    if (rc < 0) return rc;
    if (r1 < 0) return r1;
    if (r2 < 0) return r2;
    if (r3 < 0) return r3;

    unsigned total = (unsigned)nfc_classic_blocks(src->type);
    for (unsigned b = 0; b < total; b++) {
        if (cancelled(cfg)) return -ECANCELED;
        rc = write_block(nfc, tg, (int)b, src->u.cl.data + (size_t)b * NFC_BLOCK_SIZE);
        if (rc < 0) return rc;
        progress(cfg, b + 1, total);
    }
    return 0;
}

int nfc_write_gen1a(pn532_t *nfc, const nfc_dev_t *src, const pn532_target_t *tgt,
                    const nfc_write_cfg_t *cfg)
{
    if (!nfc) return -EINVAL;
    int rc = nfc_write_check(src);
    if (rc < 0) return rc;
    rc = target_ok(src, tgt);
    if (rc < 0) return rc;
    nfc->tag_write_ok = 1;
    rc = gen1a_run(nfc, src, tgt->tg, cfg);
    nfc->tag_write_ok = 0;
    return rc;
}

/* ----- Gen2 --------------------------------------------------------------------- */

static int relist(pn532_t *nfc, const uint8_t *uid, uint8_t uid_len, uint8_t *tg)
{
    int rc = pn532_list_start_ex(nfc, PN532_BRTY_106A, uid, uid_len);
    if (rc < 0) return rc;
    for (int i = 0; i < RELIST_SLICES; i++) {
        pn532_target_t t;
        rc = pn532_list_poll_ex(nfc, PN532_BRTY_106A, &t, RELIST_SLICE_MS);
        if (rc == -ETIMEDOUT) continue;
        if (rc < 0) return rc;
        if (rc == 0) return -ENODEV;
        *tg = t.tg;
        return 0;
    }
    pn532_abort(nfc);
    return -ENODEV;
}

static int auth(pn532_t *nfc, uint8_t tg, int blk, int key_b, const uint8_t *key,
                const uint8_t *uid4)
{
    uint8_t cmd[2 + NFC_KEY_LEN + 4];
    cmd[0] = key_b ? CL_AUTH_B : CL_AUTH_A;
    cmd[1] = (uint8_t)blk;
    memcpy(cmd + 2, key, NFC_KEY_LEN);
    memcpy(cmd + 2 + NFC_KEY_LEN, uid4, 4);
    return pn532_data_exchange(nfc, tg, cmd, sizeof(cmd), NULL, 0);
}

/* The dump's own key A, the factory key, then the dump's key B: a blank card
 * answers the second, a card already cloned once the first. */
static int open_sector(pn532_t *nfc, uint8_t *tg, int sector, const uint8_t *trailer,
                       const uint8_t *uid, uint8_t uid_len)
{
    struct { const uint8_t *key; int b; } tries[3] = {
        { trailer, 0 }, { DEFAULT_KEY, 0 }, { trailer + 10, 1 },
    };
    int first = nfc_classic_first_block(sector);
    for (int i = 0; i < 3; i++) {
        int rc = auth(nfc, *tg, first, tries[i].b, tries[i].key, uid + uid_len - 4);
        if (rc >= 0) return 0;
        if (rc != -ENXIO) return rc;
        rc = relist(nfc, uid, uid_len, tg);
        if (rc < 0) return rc;
    }
    return -EACCES;
}

static int gen2_run(pn532_t *nfc, const nfc_dev_t *src, const pn532_target_t *tgt,
                    const nfc_write_cfg_t *cfg)
{
    const uint8_t *data = src->u.cl.data;
    uint8_t uid[NFC_UID_MAX];
    uint8_t uid_len = tgt->uid_len;
    uint8_t tg = tgt->tg;
    memcpy(uid, tgt->uid, uid_len);
    unsigned total = (unsigned)nfc_classic_blocks(src->type), done = 0;

    for (int s = 0; s < nfc_classic_sectors(src->type); s++) {
        int first = nfc_classic_first_block(s);
        int trailer = nfc_classic_trailer_block(s);
        int rc = open_sector(nfc, &tg, s, data + (size_t)trailer * NFC_BLOCK_SIZE, uid, uid_len);
        if (rc < 0) return rc;
        for (int b = first; b <= trailer; b++) {
            if (cancelled(cfg)) return -ECANCELED;
            rc = write_block(nfc, tg, b, data + (size_t)b * NFC_BLOCK_SIZE);
            if (rc < 0) return rc;
            progress(cfg, ++done, total);
        }
        if (s == 0) {
            uid_len = src->uid_len;
            memcpy(uid, src->uid, uid_len);
            rc = relist(nfc, uid, uid_len, &tg);
            if (rc < 0) return rc;
        }
    }
    return 0;
}

int nfc_write_gen2(pn532_t *nfc, const nfc_dev_t *src, const pn532_target_t *tgt,
                   const nfc_write_cfg_t *cfg)
{
    if (!nfc) return -EINVAL;
    int rc = nfc_write_check(src);
    if (rc < 0) return rc;
    rc = target_ok(src, tgt);
    if (rc < 0) return rc;
    nfc->tag_write_ok = 1;
    rc = gen2_run(nfc, src, tgt, cfg);
    nfc->tag_write_ok = 0;
    return rc;
}
