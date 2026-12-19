/*
 * nfc_emulate — see <duneos/nfc_emulate.h>.
 *
 * References: NFC Forum Type 4 Tag Operation 2.0 (the capability container,
 * the NDEF application and the READ BINARY flow), ISO 7816-4 (status words),
 * NXP UM0701-02 (TgInitAsTarget, TgGetData, TgSetData).
 */

#include "duneos/nfc_emulate.h"
#include "duneos/nfc_ndef.h"

#include <errno.h>
#include <string.h>

#define SW_OK        0x9000
#define SW_NOT_FOUND 0x6A82
#define SW_READ_ONLY 0x6982
#define SW_OFFSET    0x6B00
#define SW_INS       0x6D00
#define SW_CLA       0x6E00

#define STEP_WAIT_MS 100u
#define TG_MODE_PICC_PASSIVE 0x05
#define SENS_RES_HI  0x04
#define SEL_RES_ISO_DEP 0x20
#define TG_INIT_LEN  38

enum { PH_START, PH_WAIT_INIT, PH_WAIT_SET, PH_WAIT_GET, PH_DONE };

static const uint8_t NDEF_AID[NFC_T4_AID_LEN] = { 0xD2, 0x76, 0x00, 0x00, 0x85, 0x01, 0x01 };

int nfc_t4_init(nfc_t4_t *t, const nfc_dev_t *src)
{
    if (!t || !src) return -EINVAL;
    memset(t, 0, sizeof(*t));
    if (!nfc_type_is_ul(src->type) || src->u.ul.pages_read <= 4) return -ENOTSUP;
    const uint8_t *mem = src->u.ul.data + 16;
    size_t len = (size_t)(src->u.ul.pages_read - 4) * 4;
    size_t off, n;
    int rc = nfc_ndef_find(mem, len, &off, &n);
    if (rc < 0) return rc;
    if (rc == 0 || n == 0 || n > 0xFFFC) return -ENOTSUP;
    t->msg = mem + off;
    t->msg_len = (uint16_t)n;
    return 0;
}

static int status(uint8_t *resp, uint16_t sw)
{
    resp[0] = (uint8_t)(sw >> 8);
    resp[1] = (uint8_t)sw;
    return 2;
}

static void cc_file(const nfc_t4_t *t, uint8_t *cc)
{
    uint16_t size = (uint16_t)(2 + t->msg_len);
    static const uint8_t head[] = { 0x00, NFC_T4_CC_LEN, 0x20, 0x00, NFC_T4_MLE,
                                    0x00, 0xFF, 0x04, 0x06,
                                    NFC_T4_FILE_NDEF >> 8, NFC_T4_FILE_NDEF & 0xFF };
    memcpy(cc, head, sizeof(head));
    cc[11] = (uint8_t)(size >> 8);
    cc[12] = (uint8_t)size;
    cc[13] = 0x00;       /* read access: open */
    cc[14] = 0xFF;       /* write access: none */
}

static size_t file_size(const nfc_t4_t *t)
{
    return t->file == NFC_T4_FILE_CC ? NFC_T4_CC_LEN : (size_t)2 + t->msg_len;
}

static void file_read(const nfc_t4_t *t, size_t off, size_t n, uint8_t *out)
{
    uint8_t cc[NFC_T4_CC_LEN];
    if (t->file == NFC_T4_FILE_CC) {
        cc_file(t, cc);
        memcpy(out, cc + off, n);
        return;
    }
    for (size_t i = 0; i < n; i++) {
        size_t at = off + i;
        if (at == 0) out[i] = (uint8_t)(t->msg_len >> 8);
        else if (at == 1) out[i] = (uint8_t)t->msg_len;
        else out[i] = t->msg[at - 2];
    }
}

static int do_select(nfc_t4_t *t, const uint8_t *c, size_t n, uint8_t *resp)
{
    if (n < 5) return status(resp, SW_NOT_FOUND);
    uint8_t p1 = c[2], lc = c[4];
    if (n < 5u + lc) return status(resp, SW_NOT_FOUND);
    const uint8_t *d = c + 5;
    if (p1 == 0x04) {
        if (lc == NFC_T4_AID_LEN && memcmp(d, NDEF_AID, NFC_T4_AID_LEN) == 0) {
            t->app = 1;
            t->file = 0;
            return status(resp, SW_OK);
        }
        return status(resp, SW_NOT_FOUND);
    }
    if (p1 == 0x00 && lc == 2 && t->app) {
        uint16_t id = (uint16_t)((d[0] << 8) | d[1]);
        if (id == NFC_T4_FILE_CC || id == NFC_T4_FILE_NDEF) {
            t->file = id;
            return status(resp, SW_OK);
        }
    }
    return status(resp, SW_NOT_FOUND);
}

static int do_read(const nfc_t4_t *t, const uint8_t *c, size_t n, uint8_t *resp)
{
    if (!t->app || !t->file) return status(resp, SW_NOT_FOUND);
    size_t off = (size_t)((c[2] << 8) | c[3]);
    size_t le = n > 4 ? c[4] : 256;
    if (le == 0) le = 256;
    size_t size = file_size(t);
    if (off > size) return status(resp, SW_OFFSET);
    if (le > NFC_T4_MLE) le = NFC_T4_MLE;
    if (le > size - off) le = size - off;
    file_read(t, off, le, resp);
    status(resp + le, SW_OK);
    return (int)le + 2;
}

int nfc_t4_apdu(nfc_t4_t *t, const uint8_t *cmd, size_t n, uint8_t *resp, size_t cap)
{
    if (!t || !cmd || !resp || cap < 2u + NFC_T4_MLE) return -ENOBUFS;
    if (n < 4 || cmd[0] != 0x00) return status(resp, SW_CLA);
    switch (cmd[1]) {
    case 0xA4: return do_select(t, cmd, n, resp);
    case 0xB0: return do_read(t, cmd, n, resp);
    case 0xD6: return status(resp, SW_READ_ONLY);
    default:   return status(resp, SW_INS);
    }
}

/* ----- the PN532 side --------------------------------------------------------- */

int nfc_emu_init(nfc_emu_t *e, pn532_t *nfc, const nfc_dev_t *src,
                 const uint8_t uid3[3], const volatile int *cancel)
{
    if (!e || !nfc) return -EINVAL;
    memset(e, 0, sizeof(*e));
    int rc = nfc_t4_init(&e->t4, src);
    if (rc < 0) return rc;
    e->nfc = nfc;
    e->cancel = cancel;
    if (uid3) memcpy(e->uid3, uid3, 3);
    e->phase = PH_START;
    return 0;
}

static int send_init(nfc_emu_t *e)
{
    uint8_t cmd[TG_INIT_LEN];
    memset(cmd, 0, sizeof(cmd));
    cmd[0] = PN532_CMD_TG_INIT_AS_TARGET;
    cmd[1] = TG_MODE_PICC_PASSIVE;
    cmd[2] = SENS_RES_HI;
    cmd[3] = 0x00;
    memcpy(cmd + 4, e->uid3, 3);
    cmd[7] = SEL_RES_ISO_DEP;
    return pn532_send(e->nfc, cmd, sizeof(cmd), PN532_ACK_TIMEOUT_MS);
}

static int answer(nfc_emu_t *e, const uint8_t *apdu, size_t n)
{
    uint8_t out[1 + 2 + NFC_T4_MLE];
    int rc = nfc_t4_apdu(&e->t4, apdu, n, out + 1, sizeof(out) - 1);
    if (rc < 0) return rc;
    out[0] = PN532_CMD_TG_SET_DATA;
    e->apdus++;
    rc = pn532_send(e->nfc, out, (size_t)rc + 1, PN532_ACK_TIMEOUT_MS);
    if (rc < 0) return rc;
    e->phase = PH_WAIT_SET;
    return NFC_EMU_MORE;
}

static int stop(nfc_emu_t *e, int rc)
{
    e->phase = PH_DONE;
    pn532_abort(e->nfc);
    return rc;
}

static int step_wait_set(nfc_emu_t *e, uint8_t *resp, size_t cap)
{
    static const uint8_t get[] = { PN532_CMD_TG_GET_DATA };
    int rc = pn532_receive(e->nfc, PN532_CMD_TG_SET_DATA, resp, cap, STEP_WAIT_MS);
    if (rc == -ETIMEDOUT) return NFC_EMU_MORE;
    if (rc < 0) return stop(e, rc);
    if (rc < 2 || resp[1] != 0) { e->phase = PH_START; return NFC_EMU_MORE; }
    rc = pn532_send(e->nfc, get, sizeof(get), PN532_ACK_TIMEOUT_MS);
    if (rc < 0) return stop(e, rc);
    e->phase = PH_WAIT_GET;
    return NFC_EMU_MORE;
}

int nfc_emu_step(nfc_emu_t *e)
{
    if (!e) return -EINVAL;
    if (e->phase == PH_DONE) return NFC_EMU_DONE;
    if (e->cancel && *e->cancel) {
        pn532_abort(e->nfc);
        pn532_release(e->nfc, 0);
        e->phase = PH_DONE;
        return NFC_EMU_DONE;
    }

    uint8_t resp[PN532_PD_MAX];
    int rc;
    switch (e->phase) {
    case PH_START:
        rc = send_init(e);
        if (rc < 0) return stop(e, rc);
        e->phase = PH_WAIT_INIT;
        return NFC_EMU_MORE;

    case PH_WAIT_INIT:
        rc = pn532_receive(e->nfc, PN532_CMD_TG_INIT_AS_TARGET, resp, sizeof(resp), STEP_WAIT_MS);
        if (rc == -ETIMEDOUT) return NFC_EMU_MORE;
        if (rc < 0) return stop(e, rc);
        if (rc < 3) { e->phase = PH_START; return NFC_EMU_MORE; }
        rc = answer(e, resp + 2, (size_t)rc - 2);
        return rc < 0 ? stop(e, rc) : rc;

    case PH_WAIT_SET:
        return step_wait_set(e, resp, sizeof(resp));

    case PH_WAIT_GET:
        rc = pn532_receive(e->nfc, PN532_CMD_TG_GET_DATA, resp, sizeof(resp), STEP_WAIT_MS);
        if (rc == -ETIMEDOUT) return NFC_EMU_MORE;
        if (rc < 0) return stop(e, rc);
        if (rc < 3 || resp[1] != 0) { e->phase = PH_START; return NFC_EMU_MORE; }
        rc = answer(e, resp + 2, (size_t)rc - 2);
        return rc < 0 ? stop(e, rc) : rc;

    default:
        return NFC_EMU_DONE;
    }
}
