#pragma once

/*
 * nfc_reader — read a card into the model, one PN532 exchange per step.
 *
 * The app owns the loop: it calls nfc_read_step() until it stops returning
 * NFC_READ_MORE, and looks at its input between the calls, so a long
 * dictionary run is cancelled within one exchange (a few ms on the bus) rather
 * than at the end of a sector. The cancel flag is read at the top of every
 * step; when it is set the reader sends the ACK abort and InRelease, and the
 * model stays as far as it got, still serializable.
 *
 * What it reads, by type:
 *   NTAG / Ultralight   GET_VERSION, every page, the signature and counters;
 *                       a protected page range is retried once after
 *                       PWD_AUTH with the user's password, or FFFFFFFF
 *   MIFARE Classic      sector by sector, key A then key B, from the keys
 *                       already found, then the dictionary; the PN532 does
 *                       the Crypto1, so no cipher lives here
 *   ISO14443-4A         the ATS, and for a DESFire its version, free memory
 *                       and application ids (information only)
 *
 * It never writes a tag: the PN532 library refuses a modifying opcode
 * (pn532_tag_op_modifies) at the frame encoder.
 */

#include "duneos/nfc_card.h"
#include "duneos/pn532.h"

#define NFC_READ_MORE   1
#define NFC_READ_DONE   0

#define NFC_FOUND_KEYS_MAX  16
#define NFC_DESFIRE_APPS_MAX 8

/* Where the dictionary comes from. `rewind` restarts it, `next` yields one
 * key per call (1), or 0 at the end. Either may be NULL for "no dictionary". */
typedef struct {
    void (*rewind)(void *ctx);
    int  (*next)(void *ctx, uint8_t key[NFC_KEY_LEN]);
    void  *ctx;
} nfc_keys_t;

typedef struct {
    nfc_keys_t         keys;
    const volatile int *cancel;     /* non-zero stops the run */
    const uint8_t     *ul_pwd;      /* 4 bytes, or NULL for FFFFFFFF */
} nfc_read_cfg_t;

typedef struct {
    uint8_t  valid;
    uint8_t  version[7];     /* HW vendor/type/subtype/major/minor/size/protocol */
    uint32_t free_bytes;
    uint8_t  have_free;
    uint8_t  app_count;
    uint8_t  apps[NFC_DESFIRE_APPS_MAX][3];
} nfc_desfire_t;

typedef struct {
    pn532_t          *nfc;
    nfc_dev_t        *dev;
    pn532_target_t    tgt;
    nfc_read_cfg_t    cfg;
    nfc_desfire_t     desfire;
    uint8_t           phase;
    uint8_t           need_reselect;
    uint8_t           cancelled;
    uint8_t           partial;
    uint8_t           pwd_tried;
    uint8_t           pwd_ok;
    uint8_t           pwd[4];
    uint8_t           pack[2];
    uint16_t          page;
    uint8_t           counter_idx;
    int16_t           sector;
    int16_t           block;
    uint8_t           key_b;         /* authenticating with key B */
    uint8_t           key_have;      /* `key` is authenticated for this sector */
    uint8_t           found_idx;
    uint8_t           in_dict;
    uint8_t           found_n;
    uint8_t           desfire_step;
    uint8_t           key[NFC_KEY_LEN];
    uint8_t           found[NFC_FOUND_KEYS_MAX][NFC_KEY_LEN];
    uint16_t          sectors_read;
    uint16_t          sectors_open;
    uint32_t          exchanges;
} nfc_reader_t;

/* `t` is a type A target as pn532_list_poll() returned it. Fills the model's
 * header (UID, ATQA, SAK, ATS, first guess of the type). -ENOTSUP for a
 * target that is not ISO14443-A. */
int nfc_read_init(nfc_reader_t *r, pn532_t *nfc, nfc_dev_t *dev,
                  const pn532_target_t *t, const nfc_read_cfg_t *cfg);

/* One exchange. NFC_READ_MORE to call again, NFC_READ_DONE when the model is
 * as complete as this run can make it (also after a cancel), or a negative
 * errno when the chip stopped answering. In every case `dev` is usable. */
int nfc_read_step(nfc_reader_t *r);

/* Progress for a screen: units done and total (pages, or sectors). */
void nfc_read_progress(const nfc_reader_t *r, unsigned *done, unsigned *total);

/* Sectors or pages read vs. total, text for the result screen, "N/M". */
bool nfc_read_is_partial(const nfc_reader_t *r);
