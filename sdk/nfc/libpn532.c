/*
 * libpn532 — see <duneos/pn532.h>.
 *
 * Reference: NXP UM0701-02, PN532 User Manual.
 */

#include "duneos/pn532.h"
#include "duneos/i2c_ioctl.h"
#include "duneos/gpio_ioctl.h"

#include <errno.h>
#include <fcntl.h>
#include <string.h>
#include <unistd.h>

/* usleep is XSI-obsolescent — PicoLibc hides it under _POSIX_C_SOURCE.
 * The kernel exports it (symbols.c); declare it like the other SDK libs do. */
extern int usleep(unsigned int useconds);

#define RESET_SETTLE_MS 10u

/* InListPassiveTarget, 106 kbps type A: NbTg Tg SENS_RES(2) SEL_RES
 * NFCIDLength NFCID1 [ATS]. 64 frame bytes leave room for a 10-byte UID and
 * a 39-byte ATS while keeping each read near 6 ms of the shared 100 kHz bus. */
#define LIST_RESP_CAP   64u
#define XCHG_TIMEOUT_MS 300u
#define SMALL_RESP_CAP  16u

static const uint8_t ACK_FRAME[PN532_ACK_LEN]  = { 0x00, 0x00, 0xFF, 0x00, 0xFF, 0x00 };
static const uint8_t NACK_FRAME[PN532_ACK_LEN] = { 0x00, 0x00, 0xFF, 0xFF, 0x00, 0x00 };

/* The whole vocabulary this library may put on the bus; the encoder is the
 * one place every frame passes through. */
static const uint8_t ALLOWED[] = { PN532_CMD_ALLOWED };

int pn532_cmd_allowed(uint8_t cmd)
{
    for (size_t i = 0; i < sizeof(ALLOWED); i++)
        if (ALLOWED[i] == cmd) return 1;
    return 0;
}

int pn532_tag_op_modifies(uint8_t op)
{
    switch (op) {
    case 0xA0: case 0xA2: case 0xA8:
    case 0xB0: case 0xC0: case 0xC1: case 0xC2:
    case 0x40: case 0x43:
        return 1;
    default:
        return 0;
    }
}

/* The opcode a data-exchange frame hands to the tag: after Tg for
 * InDataExchange, first for InCommunicateThru. */
static int tag_payload_modifies(const uint8_t *pd, size_t n)
{
    if (pd[0] == PN532_CMD_IN_DATA_EXCHANGE)
        return n > 2 && pn532_tag_op_modifies(pd[2]);
    if (pd[0] == PN532_CMD_IN_COMMUNICATE_THRU)
        return n > 1 && pn532_tag_op_modifies(pd[1]);
    return 0;
}

int pn532_frame_encode_ex(const uint8_t *pd, size_t n, uint8_t *out, size_t cap,
                          int allow_tag_write)
{
    if (!pd || !out || n == 0) return -EINVAL;
    if (n > PN532_PD_MAX) return -EMSGSIZE;
    if (!pn532_cmd_allowed(pd[0])) return -EPERM;
    if (!allow_tag_write && tag_payload_modifies(pd, n)) return -EPERM;
    size_t total = n + 8;
    if (cap < total) return -ENOBUFS;

    uint8_t len = (uint8_t)(n + 1);
    uint8_t sum = PN532_TFI_HOST;
    for (size_t i = 0; i < n; i++) sum = (uint8_t)(sum + pd[i]);

    out[0] = 0x00;
    out[1] = 0x00;
    out[2] = 0xFF;
    out[3] = len;
    out[4] = (uint8_t)(0x100 - len);
    out[5] = PN532_TFI_HOST;
    memcpy(out + 6, pd, n);
    out[6 + n] = (uint8_t)(0x100 - sum);
    out[7 + n] = 0x00;
    return (int)total;
}

int pn532_frame_encode(const uint8_t *pd, size_t n, uint8_t *out, size_t cap)
{
    return pn532_frame_encode_ex(pd, n, out, cap, 0);
}

int pn532_frame_decode(const uint8_t *buf, size_t len, uint8_t cmd,
                       const uint8_t **pd)
{
    if (!buf || !pd) return -EINVAL;
    if (len < 5 || buf[0] != 0x00 || buf[1] != 0x00 || buf[2] != 0xFF)
        return -EBADMSG;
    uint8_t flen = buf[3], lcs = buf[4];
    /* Q6: the extended frame (LEN = LCS = FF) cannot carry any response
     * this library asks for; the NACK (FF 00) fails the LEN check below. */
    if (flen == 0xFF && lcs == 0xFF) return -EBADMSG;
    if ((uint8_t)(flen + lcs) != 0 || flen == 0) return -EBADMSG;
    if (len < 6u + flen) return -EBADMSG;

    uint8_t sum = 0;
    for (size_t i = 0; i <= flen; i++) sum = (uint8_t)(sum + buf[5 + i]);
    if (sum != 0) return -EBADMSG;

    uint8_t tfi = buf[5];
    if (flen == 1 && tfi == 0x7F) return -EIO;
    if (tfi != PN532_TFI_CHIP) return -EPROTO;
    if (flen < 2 || buf[6] != (uint8_t)(cmd + 1)) return -EPROTO;

    *pd = buf + 6;
    return flen - 1;
}

pn532_ack_t pn532_frame_ack(const uint8_t *buf, size_t len)
{
    if (!buf || len < PN532_ACK_LEN) return PN532_FRAME_OTHER;
    if (memcmp(buf, ACK_FRAME, PN532_ACK_LEN) == 0) return PN532_FRAME_ACK;
    if (memcmp(buf, NACK_FRAME, PN532_ACK_LEN) == 0) return PN532_FRAME_NACK;
    return PN532_FRAME_OTHER;
}

int pn532_parse_target_brty(const uint8_t *pd, size_t n, uint8_t brty,
                            pn532_target_t *t)
{
    if (!pd || !t) return -EINVAL;
    if (n < 2 || pd[0] != (uint8_t)(PN532_CMD_IN_LIST_PASSIVE_TARGET + 1))
        return -EBADMSG;
    if (pd[1] == 0) return 0;

    if (brty == PN532_BRTY_212F || brty == PN532_BRTY_424F) {
        /* Tg POL_RES-length RespCode IDm(8) PMm(8) [SysCode(2)]; the length
         * counts itself. */
        if (n < 4) return -EBADMSG;
        uint8_t len = pd[3];
        if (len < 18 || n < 3u + len) return -EBADMSG;
        memset(t, 0, sizeof(*t));
        t->kind = PN532_TARGET_FELICA;
        t->tg = pd[2];
        t->uid_len = 8;
        memcpy(t->uid, pd + 5, 8);
        memcpy(t->pmm, pd + 13, 8);
        if (len >= 20) t->sys_code = (uint16_t)((pd[21] << 8) | pd[22]);
        return 1;
    }
    if (brty == PN532_BRTY_106B) {
        /* Tg ATQB: 50 PUPI(4) AppData(4) ProtInfo(3) */
        if (n < 8 || pd[3] != 0x50) return -EBADMSG;
        memset(t, 0, sizeof(*t));
        t->kind = PN532_TARGET_B;
        t->tg = pd[2];
        t->uid_len = 4;
        memcpy(t->uid, pd + 4, 4);
        return 1;
    }

    if (n < 7) return -EBADMSG;
    uint8_t uid_len = pd[6];
    if (uid_len > PN532_UID_MAX || uid_len > n - 7) return -EBADMSG;
    size_t rest = n - 7 - uid_len;
    uint8_t tl = 0;
    if (rest > 0) {
        tl = pd[7 + uid_len];
        if (tl == 0 || tl > rest || tl > PN532_ATS_MAX) return -EBADMSG;
    }

    memset(t, 0, sizeof(*t));
    t->kind    = PN532_TARGET_A;
    t->tg      = pd[2];
    t->atqa    = (uint16_t)((pd[3] << 8) | pd[4]);
    t->sak     = pd[5];
    t->uid_len = uid_len;
    memcpy(t->uid, pd + 7, uid_len);
    if (tl) {
        t->ats_len = tl;
        memcpy(t->ats, pd + 7 + uid_len, tl);
    }
    return 1;
}

int pn532_parse_target(const uint8_t *pd, size_t n, pn532_target_t *t)
{
    return pn532_parse_target_brty(pd, n, PN532_BRTY_106A, t);
}

const char *pn532_card_type(uint8_t sak)
{
    switch (sak) {
    case 0x00: return "MIFARE Ultralight/NTAG";
    case 0x08: return "MIFARE Classic 1K";
    case 0x09: return "MIFARE Mini";
    case 0x18: return "MIFARE Classic 4K";
    case 0x20: return "ISO14443-4";
    default:   return "Unknown";
    }
}

/* ----- transport-agnostic commands ------------------------------------------ */

void pn532_init(pn532_t *dev, const pn532_transport_t *tp)
{
    memset(dev, 0, sizeof(*dev));
    dev->tp      = *tp;
    dev->i2c_fd  = -1;
    dev->gpio_fd = -1;
}

static void delay(pn532_t *dev, uint32_t ms)
{
    if (dev->tp.delay_ms) dev->tp.delay_ms(dev->tp.ctx, ms);
}

/* A one-byte status probe until bit 0 is set, then one read of `len` bytes
 * (status byte included). The probe keeps a long wait to one byte on the
 * shared bus every PN532_POLL_MS; nothing behind a not-ready status byte is
 * ever looked at. */
static int read_ready(pn532_t *dev, uint8_t *buf, size_t len, uint32_t timeout_ms)
{
    uint32_t waited = 0;
    for (;;) {
        uint8_t st = 0;
        int rc = dev->tp.read(dev->tp.ctx, &st, 1);
        if (rc < 0) return rc;
        if (st & PN532_I2C_READY) {
            rc = dev->tp.read(dev->tp.ctx, buf, len);
            if (rc < 0) return rc;
            if (buf[0] & PN532_I2C_READY) return 0;
        }
        if (waited >= timeout_ms) return -ETIMEDOUT;
        delay(dev, PN532_POLL_MS);
        waited += PN532_POLL_MS;
    }
}

int pn532_send(pn532_t *dev, const uint8_t *pd, size_t n, uint32_t ack_timeout_ms)
{
    if (!dev) return -EINVAL;
    uint8_t frame[PN532_FRAME_MAX];
    int flen = pn532_frame_encode_ex(pd, n, frame, sizeof(frame), dev->tag_write_ok);
    if (flen < 0) return flen;
    int rc = dev->tp.write(dev->tp.ctx, frame, (size_t)flen);
    if (rc < 0) return rc;

    uint8_t ack[1 + PN532_ACK_LEN];
    rc = read_ready(dev, ack, sizeof(ack), ack_timeout_ms);
    if (rc < 0) return rc;
    switch (pn532_frame_ack(ack + 1, PN532_ACK_LEN)) {
    case PN532_FRAME_ACK:  return 0;
    case PN532_FRAME_NACK: return -EAGAIN;
    default:               return -EPROTO;
    }
}

int pn532_receive(pn532_t *dev, uint8_t cmd, uint8_t *resp, size_t cap,
                  uint32_t timeout_ms)
{
    if (!dev || !resp || cap == 0) return -EINVAL;
    if (cap > PN532_PD_MAX) cap = PN532_PD_MAX;
    uint8_t buf[1 + PN532_FRAME_MAX];
    size_t want = 1 + 8 + cap;
    int rc = read_ready(dev, buf, want, timeout_ms);
    if (rc < 0) return rc;
    const uint8_t *pd;
    int n = pn532_frame_decode(buf + 1, want - 1, cmd, &pd);
    if (n < 0) return n;
    if ((size_t)n > cap) return -ENOBUFS;
    memcpy(resp, pd, (size_t)n);
    return n;
}

int pn532_abort(pn532_t *dev)
{
    if (!dev) return -EINVAL;
    return dev->tp.write(dev->tp.ctx, ACK_FRAME, sizeof(ACK_FRAME));
}

static int exchange(pn532_t *dev, const uint8_t *pd, size_t n,
                    uint8_t *resp, size_t cap)
{
    int rc = pn532_send(dev, pd, n, PN532_ACK_TIMEOUT_MS);
    if (rc < 0) return rc;
    return pn532_receive(dev, pd[0], resp, cap, PN532_RESP_TIMEOUT_MS);
}

int pn532_wake(pn532_t *dev)
{
    static const uint8_t sam[] = { PN532_CMD_SAM_CONFIGURATION, 0x01, 0x14, 0x01 };
    uint8_t resp[SMALL_RESP_CAP];
    int rc = exchange(dev, sam, sizeof(sam), resp, sizeof(resp));
    if (rc == -EAGAIN || rc == -ETIMEDOUT || rc == -EIO)
        rc = exchange(dev, sam, sizeof(sam), resp, sizeof(resp));
    return rc < 0 ? rc : 0;
}

int pn532_get_firmware(pn532_t *dev, pn532_fw_t *fw)
{
    if (!fw) return -EINVAL;
    static const uint8_t cmd[] = { PN532_CMD_GET_FIRMWARE_VERSION };
    uint8_t resp[SMALL_RESP_CAP];
    int n = exchange(dev, cmd, sizeof(cmd), resp, sizeof(resp));
    if (n < 0) return n;
    if (n < 5) return -EBADMSG;
    fw->ic      = resp[1];
    fw->ver     = resp[2];
    fw->rev     = resp[3];
    fw->support = resp[4];
    return 0;
}

int pn532_list_start_ex(pn532_t *dev, uint8_t brty, const uint8_t *init,
                        size_t init_len)
{
    uint8_t cmd[3 + PN532_UID_MAX + 8];
    if (init_len > sizeof(cmd) - 3) return -EINVAL;
    if (init_len && !init) return -EINVAL;
    cmd[0] = PN532_CMD_IN_LIST_PASSIVE_TARGET;
    cmd[1] = 0x01;
    cmd[2] = brty;
    if (init_len) memcpy(cmd + 3, init, init_len);
    return pn532_send(dev, cmd, 3 + init_len, PN532_ACK_TIMEOUT_MS);
}

int pn532_list_start(pn532_t *dev)
{
    return pn532_list_start_ex(dev, PN532_BRTY_106A, NULL, 0);
}

int pn532_list_poll_ex(pn532_t *dev, uint8_t brty, pn532_target_t *t,
                       uint32_t slice_ms)
{
    if (!t) return -EINVAL;
    uint8_t resp[LIST_RESP_CAP];
    int n = pn532_receive(dev, PN532_CMD_IN_LIST_PASSIVE_TARGET, resp,
                          sizeof(resp), slice_ms);
    if (n < 0) return n;
    return pn532_parse_target_brty(resp, (size_t)n, brty, t);
}

int pn532_list_poll(pn532_t *dev, pn532_target_t *t, uint32_t slice_ms)
{
    return pn532_list_poll_ex(dev, PN532_BRTY_106A, t, slice_ms);
}

int pn532_release(pn532_t *dev, uint8_t tg)
{
    const uint8_t cmd[] = { PN532_CMD_IN_RELEASE, tg };
    uint8_t resp[SMALL_RESP_CAP];
    int n = exchange(dev, cmd, sizeof(cmd), resp, sizeof(resp));
    if (n < 0) return n;
    if (n < 2) return -EBADMSG;
    dev->last_status = resp[1];
    return resp[1] ? -ENXIO : 0;
}

/* Send `cmd`, read its answer: PD = code, status, data. */
static int tag_exchange(pn532_t *dev, const uint8_t *cmd, size_t n,
                        uint8_t *rx, size_t cap)
{
    if (!dev || (cap && !rx)) return -EINVAL;
    uint8_t resp[PN532_PD_MAX];
    size_t rcap = cap + 2 < sizeof(resp) ? cap + 2 : sizeof(resp);
    int rc = pn532_send(dev, cmd, n, PN532_ACK_TIMEOUT_MS);
    if (rc < 0) return rc;
    rc = pn532_receive(dev, cmd[0], resp, rcap, XCHG_TIMEOUT_MS);
    if (rc < 0) return rc;
    if (rc < 2) return -EBADMSG;
    dev->last_status = resp[1];
    if (resp[1] != 0) return -ENXIO;
    if (rx) memcpy(rx, resp + 2, (size_t)rc - 2);
    return rc - 2;
}

int pn532_data_exchange(pn532_t *dev, uint8_t tg, const uint8_t *tx, size_t n,
                        uint8_t *rx, size_t cap)
{
    uint8_t cmd[PN532_PD_MAX];
    if (!tx || n == 0 || n > sizeof(cmd) - 2) return -EINVAL;
    cmd[0] = PN532_CMD_IN_DATA_EXCHANGE;
    cmd[1] = tg;
    memcpy(cmd + 2, tx, n);
    return tag_exchange(dev, cmd, n + 2, rx, cap);
}

int pn532_communicate_thru(pn532_t *dev, const uint8_t *tx, size_t n,
                           uint8_t *rx, size_t cap)
{
    uint8_t cmd[PN532_PD_MAX];
    if (!tx || n == 0 || n > sizeof(cmd) - 1) return -EINVAL;
    cmd[0] = PN532_CMD_IN_COMMUNICATE_THRU;
    memcpy(cmd + 1, tx, n);
    return tag_exchange(dev, cmd, n + 1, rx, cap);
}

int pn532_read_reg(pn532_t *dev, uint16_t reg, uint8_t *val)
{
    if (!val) return -EINVAL;
    const uint8_t cmd[] = { PN532_CMD_READ_REGISTER, (uint8_t)(reg >> 8), (uint8_t)reg };
    uint8_t resp[SMALL_RESP_CAP];
    int n = exchange(dev, cmd, sizeof(cmd), resp, sizeof(resp));
    if (n < 0) return n;
    if (n < 2) return -EBADMSG;
    *val = resp[1];
    return 0;
}

int pn532_write_reg(pn532_t *dev, uint16_t reg, uint8_t val)
{
    const uint8_t cmd[] = { PN532_CMD_WRITE_REGISTER, (uint8_t)(reg >> 8), (uint8_t)reg, val };
    uint8_t resp[SMALL_RESP_CAP];
    int n = exchange(dev, cmd, sizeof(cmd), resp, sizeof(resp));
    return n < 0 ? n : 0;
}

/* ----- production transport --------------------------------------------- */

static int neg_errno(void)
{
    return errno ? -errno : -EIO;
}

static int fd_write(void *ctx, const uint8_t *buf, size_t len)
{
    pn532_t *dev = ctx;
    ssize_t n = write(dev->i2c_fd, buf, len);
    if (n < 0) return neg_errno();
    return (size_t)n == len ? 0 : -EIO;
}

static int fd_read(void *ctx, uint8_t *buf, size_t len)
{
    pn532_t *dev = ctx;
    ssize_t n = read(dev->i2c_fd, buf, len);
    if (n < 0) return neg_errno();
    return (size_t)n == len ? 0 : -EIO;
}

static void fd_delay(void *ctx, uint32_t ms)
{
    (void)ctx;
    usleep(ms * 1000u);
}

int pn532_open(pn532_t *dev, const pn532_cfg_t *cfg)
{
    if (!dev || !cfg || !cfg->i2c_dev) return -EINVAL;
    pn532_transport_t tp = { fd_write, fd_read, fd_delay, dev };
    pn532_init(dev, &tp);

    int fd = open(cfg->i2c_dev, O_RDWR);
    if (fd < 0) return neg_errno();
    if (ioctl(fd, I2C_SLAVE, (void *)(uintptr_t)cfg->addr) != 0) {
        int rc = neg_errno();
        close(fd);
        return rc;
    }
    dev->i2c_fd = fd;

    if (cfg->reset_pin >= 0) {
        int chip = open("/dev/gpiochip0", O_RDWR);
        if (chip < 0) {
            int rc = neg_errno();
            pn532_close(dev);
            return rc;
        }
        /* The request sets the level before the direction: the output latch is
         * high when the driver turns on, so RSTPDN never sees a low edge from
         * us (Q3). */
        uint32_t offset = (uint32_t)cfg->reset_pin;
        uint64_t flags  = GPIO_V2_LINE_FLAG_OUTPUT;
        dev->gpio_fd = gpio_v2_request(chip, &offset, 1, &flags, 1, "libpn532");
        int rc = dev->gpio_fd < 0 ? neg_errno() : 0;
        close(chip);
        if (rc) {
            pn532_close(dev);
            return rc;
        }
        delay(dev, RESET_SETTLE_MS);
    }
    return 0;
}

void pn532_close(pn532_t *dev)
{
    if (!dev) return;
    if (dev->gpio_fd >= 0) close(dev->gpio_fd);
    if (dev->i2c_fd >= 0) close(dev->i2c_fd);
    dev->gpio_fd = -1;
    dev->i2c_fd  = -1;
}
