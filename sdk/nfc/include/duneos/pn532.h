#pragma once

/*
 * libpn532 — NXP PN532 NFC controller over I2C, from userspace.
 *
 * Reference: NXP UM0701-02, PN532 User Manual (normal information frame,
 * ACK/NACK, error frame, I2C status byte, SAMConfiguration,
 * GetFirmwareVersion, InListPassiveTarget).
 *
 * Two layers in one file, separable on purpose:
 *   - framing, ACK recognition, status-byte polling and response parsing run
 *     over an injected transport (pn532_transport_t) and touch no fd, so they
 *     are host-compiled and host-tested against a fake transport;
 *   - pn532_open() supplies the production transport: /dev/i2c-N with the
 *     chip's address latched, and /dev/gpiochip0 for the reset line.
 *
 * Board facts (device path, address, reset pin) are not read here: the
 * caller passes them from <duneos/board.h> (DUNEOS_NFC_*), so this file
 * never depends on a generated header.
 *
 * The frame encoder is the one place every command passes, and it carries the
 * whole vocabulary this library may put on the bus (PN532_CMD_ALLOWED): the
 * three of the original reader plus the data-exchange, register, release and
 * target-mode commands the NFC app needs. Any other command byte is refused
 * with -EPERM before it reaches the bus. A tag-modifying opcode inside an
 * InDataExchange or InCommunicateThru payload (MIFARE WRITE, Ultralight
 * WRITE, value blocks, the Gen1a backdoor) is refused the same way, so the
 * read path cannot alter a card; only an explicit write API unlocks them, by
 * raising pn532_t.tag_write_ok for the length of its own run (nfc_write.c).
 *
 * Errors follow ADR 001: 0 (or a count) on success, -errno on failure.
 */

#include <stddef.h>
#include <stdint.h>

#define PN532_TFI_HOST 0xD4
#define PN532_TFI_CHIP 0xD5

#define PN532_CMD_GET_FIRMWARE_VERSION   0x02
#define PN532_CMD_SAM_CONFIGURATION      0x14
#define PN532_CMD_IN_LIST_PASSIVE_TARGET 0x4A
#define PN532_CMD_READ_REGISTER          0x06
#define PN532_CMD_WRITE_REGISTER         0x08
#define PN532_CMD_RF_CONFIGURATION       0x32
#define PN532_CMD_IN_DATA_EXCHANGE       0x40
#define PN532_CMD_IN_COMMUNICATE_THRU    0x42
#define PN532_CMD_IN_RELEASE             0x52
#define PN532_CMD_TG_INIT_AS_TARGET      0x8C
#define PN532_CMD_TG_GET_DATA            0x86
#define PN532_CMD_TG_SET_DATA            0x8E

/* Every command byte the encoder accepts. Anything else is -EPERM. */
#define PN532_CMD_ALLOWED                                                     \
    PN532_CMD_GET_FIRMWARE_VERSION, PN532_CMD_SAM_CONFIGURATION,              \
    PN532_CMD_IN_LIST_PASSIVE_TARGET, PN532_CMD_READ_REGISTER,                \
    PN532_CMD_WRITE_REGISTER, PN532_CMD_RF_CONFIGURATION,                     \
    PN532_CMD_IN_DATA_EXCHANGE, PN532_CMD_IN_COMMUNICATE_THRU,                \
    PN532_CMD_IN_RELEASE, PN532_CMD_TG_INIT_AS_TARGET,                        \
    PN532_CMD_TG_GET_DATA, PN532_CMD_TG_SET_DATA

#define PN532_BRTY_106A    0x00
#define PN532_BRTY_212F    0x01
#define PN532_BRTY_424F    0x02
#define PN532_BRTY_106B    0x03

#define PN532_ATS_MAX      40
#define PN532_TARGET_A     0
#define PN532_TARGET_FELICA 1
#define PN532_TARGET_B     2

/* Normal information frame: LEN counts TFI + PD and is one byte. */
#define PN532_PD_MAX    254
/* 00 00 FF LEN LCS TFI PD... DCS 00 */
#define PN532_FRAME_MAX (PN532_PD_MAX + 8)
#define PN532_ACK_LEN   6

#define PN532_IC_PN532  0x32
#define PN532_UID_MAX   10

/* I2C status byte, first byte of every host read: bit 0 = ready. */
#define PN532_I2C_READY 0x01

/* Q4 timings, in milliseconds. */
#define PN532_POLL_MS        5u
#define PN532_ACK_TIMEOUT_MS 10u
#define PN532_RESP_TIMEOUT_MS 100u

/*
 * The I2C transport. `write` and `read` are each one I2C transaction to the
 * chip's address: a read always starts with the status byte. Both return 0
 * or -errno. `delay_ms` waits at least `ms` milliseconds.
 */
typedef struct {
    int  (*write)(void *ctx, const uint8_t *buf, size_t len);
    int  (*read)(void *ctx, uint8_t *buf, size_t len);
    void (*delay_ms)(void *ctx, uint32_t ms);
    void  *ctx;
} pn532_transport_t;

typedef struct {
    const char *i2c_dev;     /* "/dev/i2c-0" */
    uint8_t     addr;        /* 7-bit, 0x24 */
    int         reset_pin;   /* RSTPDN, driven high on open; -1 = not wired */
} pn532_cfg_t;

typedef struct {
    pn532_transport_t tp;
    int               i2c_fd;    /* production transport only, else -1 */
    int               gpio_fd;
    uint8_t           last_status; /* status byte of the last exchange answer */
    uint8_t           tag_write_ok; /* set only by the write API, around its own frames */
} pn532_t;

typedef struct {
    uint8_t ic;
    uint8_t ver;
    uint8_t rev;
    uint8_t support;
} pn532_fw_t;

typedef struct {
    uint8_t  tg;
    uint16_t atqa;           /* first received byte is the MSB */
    uint8_t  sak;
    uint8_t  uid_len;
    uint8_t  uid[PN532_UID_MAX]; /* NFCID1; the IDm of a FeliCa, the PUPI of a type B */
    uint8_t  ats_len;            /* type A ISO14443-4: the ATS, TL byte included */
    uint8_t  ats[PN532_ATS_MAX];
    uint8_t  kind;               /* PN532_TARGET_* */
    uint8_t  pmm[8];             /* FeliCa */
    uint16_t sys_code;           /* FeliCa, 0 when the answer carries none */
} pn532_target_t;

typedef enum {
    PN532_FRAME_OTHER = 0,
    PN532_FRAME_ACK   = 1,
    PN532_FRAME_NACK  = 2,
} pn532_ack_t;

/* ----- pure framing --------------------------------------------------------- */

/* Encode `pd` (command byte first) into a host-to-chip frame in `out`.
 * Returns the frame length. -EINVAL for an empty payload, -EMSGSIZE above
 * PN532_PD_MAX, -EPERM for a command byte outside PN532_CMD_ALLOWED or a
 * tag-modifying opcode in a data-exchange payload, -ENOBUFS when `cap` is short. Nothing is written to `out` on error. */
int pn532_frame_encode(const uint8_t *pd, size_t n, uint8_t *out, size_t cap);

/* The same, with the tag-modifying opcodes allowed when `allow_tag_write`. */
int pn532_frame_encode_ex(const uint8_t *pd, size_t n, uint8_t *out, size_t cap,
                          int allow_tag_write);

/* Decode a chip-to-host frame answering `cmd`. On success *pd points at the
 * PD bytes inside `buf` (response code first) and their count is returned.
 *   -EBADMSG  wrong preamble, bad LCS or DCS, truncated, extended frame
 *   -EPROTO   TFI is not D5, or the response code is not cmd + 1
 *   -EIO      the application error frame (the chip reported an error) */
int pn532_frame_decode(const uint8_t *buf, size_t len, uint8_t cmd,
                       const uint8_t **pd);

pn532_ack_t pn532_frame_ack(const uint8_t *buf, size_t len);

/* True when `cmd` is in PN532_CMD_ALLOWED. */
int pn532_cmd_allowed(uint8_t cmd);

/* True for a tag opcode that changes a card: MIFARE/Ultralight WRITE, the
 * value-block commands and the Gen1a backdoor bytes. */
int pn532_tag_op_modifies(uint8_t op);

/* InListPassiveTarget response PD (response code 0x4B first), 106 kbps
 * type A. Returns 1 with *t filled, 0 when NbTg = 0, -EBADMSG when the
 * payload is short or the UID length is > PN532_UID_MAX or overruns it, or
 * when the ATS that follows the UID overruns the payload. */
int pn532_parse_target(const uint8_t *pd, size_t n, pn532_target_t *t);

/* The same for a poll at `brty`: PN532_BRTY_106A as above, 212/424 FeliCa
 * (IDm, PMm, system code) and 106B (PUPI). */
int pn532_parse_target_brty(const uint8_t *pd, size_t n, uint8_t brty,
                            pn532_target_t *t);

/* SAK-only guess; ambiguous SAKs map to "Unknown" (Q2). */
const char *pn532_card_type(uint8_t sak);

/* ----- transport-agnostic commands ------------------------------------------ */

/* Bind a device to a transport. No bus traffic. */
void pn532_init(pn532_t *dev, const pn532_transport_t *tp);

/* Write a command frame and wait up to `ack_timeout_ms` for the ACK. A NACK
 * is -EAGAIN, any other answer -EPROTO; no response is read in either case. */
int pn532_send(pn532_t *dev, const uint8_t *pd, size_t n, uint32_t ack_timeout_ms);

/* Wait up to `timeout_ms` for the response to `cmd`, read and decode it into
 * `resp` (response code first). Returns the PD count, -ETIMEDOUT when the
 * status byte never reports ready. */
int pn532_receive(pn532_t *dev, uint8_t cmd, uint8_t *resp, size_t cap,
                  uint32_t timeout_ms);

/* Write the ACK frame: the chip abandons the command in progress. */
int pn532_abort(pn532_t *dev);

/* SAMConfiguration normal mode, timeout 0x14, IRQ on — the chip leaves its
 * power-on LowVbat state. The first exchange after power-up is retried once
 * on NACK or timeout, the I2C wake-up. */
int pn532_wake(pn532_t *dev);

int pn532_get_firmware(pn532_t *dev, pn532_fw_t *fw);

/* Issue InListPassiveTarget (MaxTg 1, 106 kbps type A) and wait for its
 * ACK. The chip then searches until a tag answers. */
int pn532_list_start(pn532_t *dev);

/* Wait up to `slice_ms` for the InListPassiveTarget response. Returns 1 with
 * *t filled, 0 when the chip reports no target, -ETIMEDOUT when the command
 * is still outstanding (call again, or pn532_abort()). */
int pn532_list_poll(pn532_t *dev, pn532_target_t *t, uint32_t slice_ms);

/* InListPassiveTarget with a modulation and optional InitiatorData (a UID
 * selects that card, a FeliCa payload carries the polling request). */
int pn532_list_start_ex(pn532_t *dev, uint8_t brty, const uint8_t *init,
                        size_t init_len);
int pn532_list_poll_ex(pn532_t *dev, uint8_t brty, pn532_target_t *t,
                       uint32_t slice_ms);

/* InRelease: let go of target `tg` (0 = all). */
int pn532_release(pn532_t *dev, uint8_t tg);

/* InDataExchange with MIFARE-level framing (auth, read) or an ISO-DEP
 * APDU. Returns the data length copied to `rx`, -ENXIO when the chip or
 * the card reported a non-zero status (it is left in dev->last_status), or
 * the transport error. A modifying first byte is -EPERM. */
int pn532_data_exchange(pn532_t *dev, uint8_t tg, const uint8_t *tx, size_t n,
                        uint8_t *rx, size_t cap);

/* InCommunicateThru: a raw frame with CRC handled by the chip, as an
 * Ultralight or NTAG command needs. Same return convention. */
int pn532_communicate_thru(pn532_t *dev, const uint8_t *tx, size_t n,
                           uint8_t *rx, size_t cap);

/* ReadRegister / WriteRegister of one 16-bit chip register (the CIU ones the
 * Gen1a backdoor needs: TxMode 0x6302, RxMode 0x6303, BitFraming 0x633D). */
#define PN532_REG_TXMODE     0x6302
#define PN532_REG_RXMODE     0x6303
#define PN532_REG_BITFRAMING 0x633D

int pn532_read_reg(pn532_t *dev, uint16_t reg, uint8_t *val);
int pn532_write_reg(pn532_t *dev, uint16_t reg, uint8_t val);

/* ----- production transport (/dev/i2c-N + /dev/gpiochip0) ------------------ */

/* Open the bus and latch cfg->addr. When cfg->reset_pin >= 0, drive it high
 * (never low) and wait 10 ms before returning (Q3). */
int pn532_open(pn532_t *dev, const pn532_cfg_t *cfg);

void pn532_close(pn532_t *dev);
