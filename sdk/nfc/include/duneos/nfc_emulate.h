#pragma once

/*
 * nfc_emulate — a saved NDEF message served as an NFC Forum Type 4 tag.
 *
 * The PN532 in target mode (TgInitAsTarget, ISO14443-4 PICC) answers the
 * anti-collision and the ISO-DEP link itself; this file answers the APDUs that
 * come on top: SELECT of the NDEF application, SELECT of the capability
 * container and of the NDEF file, READ BINARY. UPDATE BINARY is refused, the
 * tag is read-only. The UID the phone sees is the PN532's: 08 xx xx xx, never
 * the saved card's, so this is an NDEF tag and not a clone.
 *
 * The state machine is driven one PN532 exchange per step like nfc_reader:
 * the app calls nfc_emu_step() until BACK, looking at its input between the
 * calls. Only a file that carries NDEF (NTAG and Ultralight) can be served;
 * a MIFARE Classic file is -ENOTSUP, since the PN532 cannot emulate Crypto1.
 *
 * The saved dump must outlive the emulation: the NDEF bytes are read in place.
 */

#include "duneos/nfc_card.h"
#include "duneos/pn532.h"

#define NFC_EMU_MORE 1
#define NFC_EMU_DONE 0

#define NFC_T4_AID_LEN   7
#define NFC_T4_MLE       0x3B
#define NFC_T4_CC_LEN    15
#define NFC_T4_FILE_CC   0xE103
#define NFC_T4_FILE_NDEF 0xE104

typedef struct {
    const uint8_t *msg;      /* the NDEF message, inside the dump */
    uint16_t       msg_len;
    uint16_t       file;     /* the file SELECTed last, 0 when none */
    uint8_t        app;      /* the NDEF application is selected */
} nfc_t4_t;

/* 0 with the message located, -ENOTSUP for a type that has no NDEF area or a
 * dump with no NDEF message in it, -EBADMSG for a malformed TLV. */
int nfc_t4_init(nfc_t4_t *t, const nfc_dev_t *src);

/* One command APDU in, the response APDU (data then SW1 SW2) out. Returns its
 * length, or -ENOBUFS when `cap` is below 2 + NFC_T4_MLE. */
int nfc_t4_apdu(nfc_t4_t *t, const uint8_t *cmd, size_t n, uint8_t *resp, size_t cap);

typedef struct {
    pn532_t            *nfc;
    nfc_t4_t            t4;
    const volatile int *cancel;
    uint8_t             uid3[3];
    uint8_t             phase;
    uint32_t            apdus;      /* command APDUs answered since the start */
} nfc_emu_t;

/* `uid3` are the three random bytes after the PN532's fixed 0x08; NULL gives
 * zeros. -ENOTSUP and -EBADMSG as nfc_t4_init(). */
int nfc_emu_init(nfc_emu_t *e, pn532_t *nfc, const nfc_dev_t *src,
                 const uint8_t uid3[3], const volatile int *cancel);

/* One exchange, bounded by a 100 ms wait. NFC_EMU_MORE to call again,
 * NFC_EMU_DONE after the cancel flag (ACK abort sent), or -errno when the
 * chip stopped answering. */
int nfc_emu_step(nfc_emu_t *e);
