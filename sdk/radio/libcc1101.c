/*
 * libcc1101 — see <duneos/cc1101.h>.
 *
 * Reference: TI CC1101 data sheet SWRS061I; errata SWRZ020.
 */

#include "duneos/cc1101.h"
#include "duneos/spidev.h"
#include "duneos/gpio_ioctl.h"

#include <errno.h>
#include <fcntl.h>
#include <string.h>
#include <unistd.h>

/* usleep is XSI-obsolescent — PicoLibc hides it under _POSIX_C_SOURCE.
 * The kernel exports it (symbols.c); declare it like the other SDK libs do. */
extern int usleep(unsigned int useconds);

#define RDY_RETRY_US     100u
#define XOSC_SETTLE_US   1000u
#define STATE_POLL_US    100u
#define STATE_POLL_MAX   30
/* RSSI is valid a few symbol periods after RX is entered; at the ~58 kHz
 * filter configured below that is well under a millisecond. */
#define RSSI_SETTLE_US   1000u

#define MARCSTATE_MASK   0x1F
#define LAST_STATUS_ADDR 0x3D
/* TEST0, the last configuration register. A configuration burst must not
 * auto-increment past it into PATABLE (0x3E) or the TX FIFO (0x3F); those two
 * are reached only through cc1101_write_patable() / cc1101_write_fifo(). */
#define LAST_CONFIG_ADDR 0x2E

void cc1101_init(cc1101_t *dev, const cc1101_transport_t *tp, uint32_t xosc_hz)
{
    memset(dev, 0, sizeof(*dev));
    dev->tp      = *tp;
    dev->xosc_hz = xosc_hz ? xosc_hz : CC1101_DEFAULT_XOSC_HZ;
    dev->spi_fd   = -1;
    dev->gpio_fd  = -1;
    dev->gdo0_fd  = -1;
    dev->sw_fd    = -1;
    dev->sw1_pin  = -1;
    dev->sw2_pin  = -1;
    dev->gdo0_pin = -1;
}

static void delay(cc1101_t *dev, uint32_t us)
{
    if (dev->tp.delay_us) dev->tp.delay_us(dev->tp.ctx, us);
}

/* One CS-framed access, repeated while the chip answers CHIP_RDYn: until
 * SO goes low the bytes it clocks out are not register contents, and the
 * kernel's hardware CS cannot wait for SO before clocking. */
static int cc_access(cc1101_t *dev, const uint8_t *tx, uint8_t *rx, size_t len)
{
    for (int i = 0; i < CC1101_RDY_RETRIES; i++) {
        int rc = dev->tp.xfer(dev->tp.ctx, tx, rx, len);
        if (rc < 0) return rc;
        dev->status = rx[0];
        if (!(rx[0] & CC1101_STATUS_CHIP_RDYN)) return 0;
        delay(dev, RDY_RETRY_US);
    }
    return -EBUSY;
}

static int valid_reg(uint8_t addr)
{
    return addr < CC1101_PARTNUM;
}

static int valid_burst(uint8_t addr, size_t n)
{
    return n > 0 && n <= CC1101_BURST_MAX && addr <= LAST_CONFIG_ADDR
        && n - 1 <= (size_t)(LAST_CONFIG_ADDR - addr);
}

/* The whitelist: the receive subset plus the transmit pair STX/SFTX. A strobe
 * outside this set is refused rather than forwarded. */
static int allowed_strobe(uint8_t cmd)
{
    switch (cmd) {
    case CC1101_SRES: case CC1101_SCAL: case CC1101_SRX:
    case CC1101_STX:  case CC1101_SIDLE: case CC1101_SFRX:
    case CC1101_SFTX: case CC1101_SNOP:
        return 1;
    default:
        return 0;
    }
}

int cc1101_strobe(cc1101_t *dev, uint8_t cmd)
{
    if (!dev || !allowed_strobe(cmd)) return -EINVAL;
    uint8_t rx[1];
    return cc_access(dev, &cmd, rx, 1);
}

int cc1101_read_burst(cc1101_t *dev, uint8_t addr, uint8_t *buf, size_t n)
{
    if (!dev || !buf || !valid_burst(addr, n))
        return -EINVAL;
    uint8_t tx[CC1101_BURST_MAX + 1];
    uint8_t rx[CC1101_BURST_MAX + 1];
    memset(tx, 0, n + 1);
    tx[0] = (uint8_t)(CC1101_READ | CC1101_BURST | addr);
    int rc = cc_access(dev, tx, rx, n + 1);
    if (rc < 0) return rc;
    memcpy(buf, rx + 1, n);
    return 0;
}

int cc1101_write_burst(cc1101_t *dev, uint8_t addr, const uint8_t *buf, size_t n)
{
    if (!dev || !buf || !valid_burst(addr, n))
        return -EINVAL;
    uint8_t tx[CC1101_BURST_MAX + 1];
    uint8_t rx[CC1101_BURST_MAX + 1];
    tx[0] = (uint8_t)(CC1101_BURST | addr);
    memcpy(tx + 1, buf, n);
    return cc_access(dev, tx, rx, n + 1);
}

int cc1101_read_reg(cc1101_t *dev, uint8_t addr, uint8_t *val)
{
    if (!dev || !val || !valid_reg(addr)) return -EINVAL;
    uint8_t tx[2] = { (uint8_t)(CC1101_READ | addr), 0 };
    uint8_t rx[2];
    int rc = cc_access(dev, tx, rx, 2);
    if (rc < 0) return rc;
    *val = rx[1];
    return 0;
}

int cc1101_write_reg(cc1101_t *dev, uint8_t addr, uint8_t val)
{
    if (!dev || !valid_reg(addr)) return -EINVAL;
    uint8_t tx[2] = { addr, val };
    uint8_t rx[2];
    return cc_access(dev, tx, rx, 2);
}

/* Addresses 0x30-0x3D are strobes when written or read single; the status
 * registers behind them answer only with the burst bit set. */
int cc1101_read_status(cc1101_t *dev, uint8_t addr, uint8_t *val)
{
    if (!dev || !val || addr < CC1101_PARTNUM || addr > LAST_STATUS_ADDR)
        return -EINVAL;
    uint8_t tx[2] = { (uint8_t)(CC1101_READ | CC1101_BURST | addr), 0 };
    uint8_t rx[2];
    int rc = cc_access(dev, tx, rx, 2);
    if (rc < 0) return rc;
    *val = rx[1];
    return 0;
}

int cc1101_reset(cc1101_t *dev)
{
    int rc = cc1101_strobe(dev, CC1101_SRES);
    if (rc < 0) return rc;
    delay(dev, XOSC_SETTLE_US);
    return cc1101_strobe(dev, CC1101_SNOP);
}

int cc1101_read_ids(cc1101_t *dev, uint8_t *partnum, uint8_t *version)
{
    int rc = cc1101_read_status(dev, CC1101_PARTNUM, partnum);
    if (rc < 0) return rc;
    return cc1101_read_status(dev, CC1101_VERSION, version);
}

int cc1101_read_rssi_raw(cc1101_t *dev, uint8_t *raw)
{
    if (!raw) return -EINVAL;
    uint8_t prev;
    int rc = cc1101_read_status(dev, CC1101_RSSI, &prev);
    if (rc < 0) return rc;
    for (int i = 1; i < CC1101_RSSI_TRIES; i++) {
        uint8_t cur;
        rc = cc1101_read_status(dev, CC1101_RSSI, &cur);
        if (rc < 0) return rc;
        if (cur == prev) {
            *raw = cur;
            return 0;
        }
        prev = cur;
    }
    return -EAGAIN;
}

static int in_band(uint32_t hz)
{
    return (hz >= 300000000u && hz <= 348000000u) ||
           (hz >= 387000000u && hz <= 464000000u) ||
           (hz >= 779000000u && hz <= 928000000u);
}

int cc1101_freq_word(uint32_t xosc_hz, uint32_t hz, uint32_t *word)
{
    if (!word || xosc_hz == 0 || !in_band(hz)) return -EINVAL;
    *word = (uint32_t)((((uint64_t)hz << 16) + xosc_hz / 2) / xosc_hz);
    return 0;
}

uint32_t cc1101_word_to_hz(uint32_t xosc_hz, uint32_t word)
{
    return (uint32_t)(((uint64_t)word * xosc_hz + (1u << 15)) >> 16);
}

int cc1101_set_freq(cc1101_t *dev, uint32_t hz)
{
    if (!dev) return -EINVAL;
    uint32_t w;
    int rc = cc1101_freq_word(dev->xosc_hz, hz, &w);
    if (rc < 0) return rc;
    uint8_t b[3] = { (uint8_t)(w >> 16), (uint8_t)(w >> 8), (uint8_t)w };
    return cc1101_write_burst(dev, CC1101_FREQ2, b, 3);
}

int cc1101_rssi_dbm(uint8_t raw)
{
    int half_db = (raw >= 128 ? (int)raw - 256 : (int)raw) - 2 * CC1101_RSSI_OFFSET;
    return half_db >= 0 ? half_db / 2 : -((1 - half_db) / 2);
}

int cc1101_config_rssi_scan(cc1101_t *dev)
{
    static const struct { uint8_t addr, val; } regs[] = {
        /* IF 152 kHz, the value SmartRF Studio pairs with a 58 kHz filter */
        { CC1101_FSCTRL1, 0x06 },
        /* CHANBW_E=3, CHANBW_M=3: 26 MHz / (8 * 7 * 8) = 58 kHz */
        { CC1101_MDMCFG4, 0xF7 },
        /* ASK/OOK, 16/16 sync: the FIFO stays empty while RSSI is sampled */
        { CC1101_MDMCFG2, 0x32 },
        /* FS_AUTOCAL=01 (calibrate on IDLE→RX), PO_TIMEOUT=10 */
        { CC1101_MCSM0,   0x18 },
    };
    for (size_t i = 0; i < sizeof(regs) / sizeof(regs[0]); i++) {
        int rc = cc1101_write_reg(dev, regs[i].addr, regs[i].val);
        if (rc < 0) return rc;
    }
    return 0;
}

static int wait_state(cc1101_t *dev, uint8_t want)
{
    for (int i = 0; i < STATE_POLL_MAX; i++) {
        uint8_t st;
        int rc = cc1101_read_status(dev, CC1101_MARCSTATE, &st);
        if (rc < 0) return rc;
        if ((st & MARCSTATE_MASK) == want) return 0;
        delay(dev, STATE_POLL_US);
    }
    return -ETIMEDOUT;
}

int cc1101_measure(cc1101_t *dev, uint32_t hz, int *dbm)
{
    if (!dev || !dbm) return -EINVAL;
    int rc;
    if ((rc = cc1101_strobe(dev, CC1101_SIDLE)) < 0) return rc;
    if ((rc = wait_state(dev, CC1101_MARCSTATE_IDLE)) < 0) return rc;
    if ((rc = cc1101_strobe(dev, CC1101_SFRX)) < 0) return rc;
    if ((rc = cc1101_set_freq(dev, hz)) < 0) return rc;
    if ((rc = cc1101_strobe(dev, CC1101_SRX)) < 0) return rc;
    if ((rc = wait_state(dev, CC1101_MARCSTATE_RX)) < 0) return rc;
    delay(dev, RSSI_SETTLE_US);
    uint8_t raw;
    if ((rc = cc1101_read_rssi_raw(dev, &raw)) < 0) return rc;
    *dbm = cc1101_rssi_dbm(raw);
    return 0;
}

/* ----- transmit (OOK / 2-FSK async raw timing) -------------------------- */

/* A write to a single address past the configuration range (PATABLE, TX FIFO):
 * the header carries the burst bit, then the payload, in one CS-framed access.
 * valid_burst() guards the configuration range only, so these keep their own
 * bound checks. */
static int cc_burst_write(cc1101_t *dev, uint8_t addr, const uint8_t *buf, size_t n)
{
    uint8_t tx[CC1101_BURST_MAX + 1];
    uint8_t rx[CC1101_BURST_MAX + 1];
    tx[0] = (uint8_t)(CC1101_BURST | addr);
    memcpy(tx + 1, buf, n);
    return cc_access(dev, tx, rx, n + 1);
}

int cc1101_write_patable(cc1101_t *dev, const uint8_t *table, size_t n)
{
    if (!dev || !table || n == 0 || n > CC1101_PATABLE_MAX) return -EINVAL;
    return cc_burst_write(dev, CC1101_PATABLE, table, n);
}

int cc1101_write_fifo(cc1101_t *dev, const uint8_t *buf, size_t n)
{
    if (!dev || !buf || n == 0 || n > CC1101_BURST_MAX) return -EINVAL;
    return cc_burst_write(dev, CC1101_TXFIFO, buf, n);
}

int cc1101_config_tx(cc1101_t *dev, cc1101_mod_t mod, uint8_t power)
{
    if (!dev || (mod != CC1101_MOD_OOK && mod != CC1101_MOD_2FSK))
        return -EINVAL;

    /* IOCFG0 high-Z: the chip releases GDO0 so the MCU drives it as the async
     * serial data input. PKTCTRL0 = async-serial. MCSM0 autocal on IDLE→TX.
     * OOK keys ASK (MDMCFG2 0x30) with FREND0 PA_POWER=1 so the sample picks
     * PATABLE[0]/[1]; 2-FSK (MDMCFG2 0x00) sets a ~47 kHz DEVIATN. */
    struct reg { uint8_t addr, val; };
    static const struct reg ook[] = {
        { CC1101_IOCFG0,   0x2E }, { CC1101_PKTCTRL0, 0x30 },
        { CC1101_MDMCFG2,  0x30 }, { CC1101_FREND0,   0x11 },
        { CC1101_MCSM0,    0x18 },
    };
    static const struct reg fsk[] = {
        { CC1101_IOCFG0,   0x2E }, { CC1101_PKTCTRL0, 0x30 },
        { CC1101_MDMCFG2,  0x00 }, { CC1101_DEVIATN,  0x47 },
        { CC1101_FREND0,   0x10 }, { CC1101_MCSM0,    0x18 },
    };
    const struct reg *regs = (mod == CC1101_MOD_OOK) ? ook : fsk;
    size_t nregs = (mod == CC1101_MOD_OOK) ? sizeof(ook) / sizeof(ook[0])
                                           : sizeof(fsk) / sizeof(fsk[0]);
    for (size_t i = 0; i < nregs; i++) {
        int rc = cc1101_write_reg(dev, regs[i].addr, regs[i].val);
        if (rc < 0) return rc;
    }

    /* OOK keys between PATABLE[0] (off) and PATABLE[1] (power) via FREND0
     * PA_POWER=1; 2-FSK transmits at a single level. */
    if (mod == CC1101_MOD_OOK) {
        uint8_t pa[2] = { 0x00, power };
        return cc1101_write_patable(dev, pa, 2);
    }
    return cc1101_write_patable(dev, &power, 1);
}

int cc1101_transmit_raw(cc1101_t *dev, const int32_t *durations_us, size_t n)
{
    if (!dev || !durations_us || n == 0) return -EINVAL;
    if (!dev->tp.set_data) return -ENOTSUP;

    int rc;
    if ((rc = cc1101_strobe(dev, CC1101_SIDLE)) < 0) return rc;
    if ((rc = cc1101_strobe(dev, CC1101_SFTX)) < 0) return rc;
    dev->tp.set_data(dev->tp.ctx, 0);
    if ((rc = cc1101_strobe(dev, CC1101_STX)) < 0) return rc;

    for (size_t i = 0; i < n; i++) {
        int32_t d = durations_us[i];
        dev->tp.set_data(dev->tp.ctx, d >= 0 ? 1 : 0);
        uint32_t us = (uint32_t)(d >= 0 ? (int64_t)d : -(int64_t)d);
        delay(dev, us);
    }

    dev->tp.set_data(dev->tp.ctx, 0);
    return cc1101_strobe(dev, CC1101_SIDLE);
}

/* ----- presets and receive (async serial on GDO2) ----------------------- */

/*
 * The four async presets, as register sets. Register meanings and every value
 * are from the TI CC1101 data sheet SWRS061 (section 29 register description:
 * MDMCFG4 CHANBW/DRATE_E, MDMCFG2 MOD_FORMAT, DEVIATN, AGCCTRL, FREND0, ...),
 * set to the asynchronous-serial configurations the Flipper Zero documents for
 * its sub-GHz presets (OOK 270 / 650 kHz receive filter, 2-FSK 2.38 / 47.6 kHz
 * deviation): continuous async serial (PKTCTRL0 0x32), no sync word, IF
 * 152.3 kHz, 3.79 / 4.80 kBaud. They are listed here as hardware facts, one
 * constant at a time, never copied as a block of another project's code.
 */
#define IOCFG0_HIGH_Z 0x2E
#define R_FIFOTHR  0x03
#define R_MDMCFG1  0x13
#define R_MDMCFG0  0x14
#define R_FOCCFG   0x19
#define R_WORCTRL  0x20
#define R_FREND1   0x21

static const cc1101_reg_t PRESET_OOK_270[] = {
    { CC1101_IOCFG0, 0x0D },   { R_FIFOTHR, 0x47 },  { CC1101_PKTCTRL0, 0x32 },
    { CC1101_FSCTRL1, 0x06 },  { R_MDMCFG0, 0x00 },  { R_MDMCFG1, 0x00 },
    { CC1101_MDMCFG2, 0x30 }, { CC1101_MDMCFG3, 0x32 }, { CC1101_MDMCFG4, 0x67 },
    { CC1101_MCSM0, 0x18 }, { R_FOCCFG, 0x18 },
    { CC1101_AGCCTRL0, 0x40 }, { CC1101_AGCCTRL1, 0x00 }, { CC1101_AGCCTRL2, 0x03 },
    { R_WORCTRL, 0xFB },  { CC1101_FREND0, 0x11 }, { R_FREND1, 0xB6 },
};

static const cc1101_reg_t PRESET_OOK_650[] = {
    { CC1101_IOCFG0, 0x0D },   { R_FIFOTHR, 0x47 },  { CC1101_PKTCTRL0, 0x32 },
    { CC1101_FSCTRL1, 0x06 },  { R_MDMCFG0, 0x00 },  { R_MDMCFG1, 0x00 },
    { CC1101_MDMCFG2, 0x30 }, { CC1101_MDMCFG3, 0x32 }, { CC1101_MDMCFG4, 0x17 },
    { CC1101_MCSM0, 0x18 }, { R_FOCCFG, 0x18 },
    { CC1101_AGCCTRL0, 0x91 }, { CC1101_AGCCTRL1, 0x00 }, { CC1101_AGCCTRL2, 0x07 },
    { R_WORCTRL, 0xFB },  { CC1101_FREND0, 0x11 }, { R_FREND1, 0xB6 },
};

static const cc1101_reg_t PRESET_2FSK_238[] = {
    { CC1101_IOCFG0, 0x0D },   { R_FIFOTHR, 0x47 },  { CC1101_PKTCTRL0, 0x32 },
    { CC1101_FSCTRL1, 0x06 },  { R_MDMCFG0, 0x00 },  { R_MDMCFG1, 0x02 },
    { CC1101_MDMCFG2, 0x04 }, { CC1101_MDMCFG3, 0x93 }, { CC1101_MDMCFG4, 0x67 },
    { CC1101_DEVIATN, 0x04 },
    { CC1101_MCSM0, 0x18 }, { R_FOCCFG, 0x16 },
    { CC1101_AGCCTRL0, 0x91 }, { CC1101_AGCCTRL1, 0x00 }, { CC1101_AGCCTRL2, 0x07 },
    { R_WORCTRL, 0xFB },  { CC1101_FREND0, 0x10 }, { R_FREND1, 0x56 },
};

static const cc1101_reg_t PRESET_2FSK_476[] = {
    { CC1101_IOCFG0, 0x0D },   { R_FIFOTHR, 0x47 },  { CC1101_PKTCTRL0, 0x32 },
    { CC1101_FSCTRL1, 0x06 },  { R_MDMCFG0, 0x00 },  { R_MDMCFG1, 0x02 },
    { CC1101_MDMCFG2, 0x04 }, { CC1101_MDMCFG3, 0x93 }, { CC1101_MDMCFG4, 0x67 },
    { CC1101_DEVIATN, 0x47 },
    { CC1101_MCSM0, 0x18 }, { R_FOCCFG, 0x16 },
    { CC1101_AGCCTRL0, 0x91 }, { CC1101_AGCCTRL1, 0x00 }, { CC1101_AGCCTRL2, 0x07 },
    { R_WORCTRL, 0xFB },  { CC1101_FREND0, 0x10 }, { R_FREND1, 0x56 },
};

/* OOK keys between PATABLE[0] (off) and PATABLE[1] (on, FREND0 PA_POWER=1);
 * 2-FSK transmits at PATABLE[0]. 0xC0 is +10 dBm at 433 MHz (SWRS061 table of
 * recommended PATABLE values). */
static const uint8_t PATABLE_OOK[CC1101_PATABLE_MAX]  = { 0x00, 0xC0, 0, 0, 0, 0, 0, 0 };
static const uint8_t PATABLE_2FSK[CC1101_PATABLE_MAX] = { 0xC0, 0, 0, 0, 0, 0, 0, 0 };

#define NREGS(a) (sizeof(a) / sizeof((a)[0]))

static const struct {
    const cc1101_reg_t *regs;
    size_t              n;
    const uint8_t      *patable;
    int                 ook;
} PRESETS[CC1101_RX_PRESET_COUNT] = {
    [CC1101_RX_OOK_270]  = { PRESET_OOK_270,  NREGS(PRESET_OOK_270),  PATABLE_OOK,  1 },
    [CC1101_RX_OOK_650]  = { PRESET_OOK_650,  NREGS(PRESET_OOK_650),  PATABLE_OOK,  1 },
    [CC1101_RX_2FSK_238] = { PRESET_2FSK_238, NREGS(PRESET_2FSK_238), PATABLE_2FSK, 0 },
    [CC1101_RX_2FSK_476] = { PRESET_2FSK_476, NREGS(PRESET_2FSK_476), PATABLE_2FSK, 0 },
};

int cc1101_preset_regs(cc1101_rx_preset_t preset, const cc1101_reg_t **regs,
                       size_t *n, const uint8_t **patable)
{
    if ((unsigned)preset >= CC1101_RX_PRESET_COUNT) return -EINVAL;
    if (regs) *regs = PRESETS[preset].regs;
    if (n) *n = PRESETS[preset].n;
    if (patable) *patable = PRESETS[preset].patable;
    return 0;
}

int cc1101_load_regs(cc1101_t *dev, const cc1101_reg_t *regs, size_t n,
                     const uint8_t patable[CC1101_PATABLE_MAX])
{
    if (!dev || (n > 0 && !regs) || !patable) return -EINVAL;
    for (size_t i = 0; i < n; i++)
        if (regs[i].addr > CC1101_LAST_CONFIG_REG) return -EINVAL;
    int rc;
    for (size_t i = 0; i < n; i++)
        if ((rc = cc1101_write_reg(dev, regs[i].addr, regs[i].val)) < 0) return rc;
    return cc1101_write_patable(dev, patable, CC1101_PATABLE_MAX);
}

/* The T-Embed taps the demodulated data on GDO2 and keeps GDO0 (a strapping
 * pin, the async-TX data input) released while receiving. */
static int rx_pin_map(cc1101_t *dev)
{
    int rc = cc1101_write_reg(dev, CC1101_IOCFG2, CC1101_IOCFG2_SERIAL_DATA);
    if (rc < 0) return rc;
    return cc1101_write_reg(dev, CC1101_IOCFG0, IOCFG0_HIGH_Z);
}

int cc1101_config_rx_async(cc1101_t *dev, cc1101_rx_preset_t preset, uint32_t hz)
{
    if (!dev || (unsigned)preset >= CC1101_RX_PRESET_COUNT) return -EINVAL;
    uint32_t w;
    int rc = cc1101_freq_word(dev->xosc_hz, hz, &w);
    if (rc < 0) return rc;

    if ((rc = cc1101_strobe(dev, CC1101_SIDLE)) < 0) return rc;
    if ((rc = cc1101_load_regs(dev, PRESETS[preset].regs, PRESETS[preset].n,
                               PRESETS[preset].patable)) < 0) return rc;
    if ((rc = rx_pin_map(dev)) < 0) return rc;
    if ((rc = cc1101_set_freq(dev, hz)) < 0) return rc;
    return cc1101_strobe(dev, CC1101_SRX);
}

int cc1101_config_custom_rx(cc1101_t *dev, const cc1101_reg_t *regs, size_t n,
                            const uint8_t patable[CC1101_PATABLE_MAX], uint32_t hz)
{
    if (!dev) return -EINVAL;
    uint32_t w;
    int rc = cc1101_freq_word(dev->xosc_hz, hz, &w);
    if (rc < 0) return rc;
    if ((rc = cc1101_strobe(dev, CC1101_SIDLE)) < 0) return rc;
    if ((rc = cc1101_load_regs(dev, regs, n, patable)) < 0) return rc;
    if ((rc = rx_pin_map(dev)) < 0) return rc;
    if ((rc = cc1101_set_freq(dev, hz)) < 0) return rc;
    return cc1101_strobe(dev, CC1101_SRX);
}

int cc1101_config_tx_preset(cc1101_t *dev, cc1101_rx_preset_t preset, uint8_t power)
{
    if (!dev || (unsigned)preset >= CC1101_RX_PRESET_COUNT) return -EINVAL;
    uint8_t pa[CC1101_PATABLE_MAX];
    memcpy(pa, PRESETS[preset].patable, sizeof(pa));
    if (power != 0) pa[PRESETS[preset].ook ? 1 : 0] = power;
    int rc = cc1101_strobe(dev, CC1101_SIDLE);
    if (rc < 0) return rc;
    return cc1101_load_regs(dev, PRESETS[preset].regs, PRESETS[preset].n, pa);
}

int cc1101_config_custom_tx(cc1101_t *dev, const cc1101_reg_t *regs, size_t n,
                            const uint8_t patable[CC1101_PATABLE_MAX])
{
    if (!dev) return -EINVAL;
    int rc = cc1101_strobe(dev, CC1101_SIDLE);
    if (rc < 0) return rc;
    return cc1101_load_regs(dev, regs, n, patable);
}

int cc1101_force_gdo2(cc1101_t *dev, int level)
{
    return cc1101_write_reg(dev, CC1101_IOCFG2,
                            level ? CC1101_IOCFG2_FORCE_HIGH : CC1101_IOCFG2_FORCE_LOW);
}

/* ----- production transport --------------------------------------------- */

static int neg_errno(void)
{
    return errno ? -errno : -EIO;
}

static int fd_xfer(void *ctx, const uint8_t *tx, uint8_t *rx, size_t len)
{
    cc1101_t *dev = ctx;
    struct spi_ioc_transfer x = {
        .tx_buf = (uintptr_t)tx,
        .rx_buf = (uintptr_t)rx,
        .len    = (uint32_t)len,
    };
    return ioctl(dev->spi_fd, SPI_IOC_MESSAGE(1), &x) >= 0 ? 0 : neg_errno();
}

static void fd_delay(void *ctx, uint32_t us)
{
    (void)ctx;
    usleep(us);
}

/* Hot path: one SET_VALUES per sample. The data line's direction is set once in
 * cc1101_open(), so a toggle is a single ioctl. */
static void fd_set_data(void *ctx, int level)
{
    cc1101_t *dev = ctx;
    if (dev->gdo0_fd < 0) return;
    gpio_v2_set(dev->gdo0_fd, 1, level ? 1 : 0);
}

int cc1101_open(cc1101_t *dev, const cc1101_cfg_t *cfg)
{
    if (!dev || !cfg || !cfg->spi_dev) return -EINVAL;
    cc1101_transport_t tp = { fd_xfer, fd_delay, dev, NULL };
    cc1101_init(dev, &tp, cfg->xosc_hz);

    /* The node is one chip-select, fixed by the board: the SD card and panel
     * on the same bus keep their own clock because each has its own device. */
    int fd = open(cfg->spi_dev, O_RDWR);
    if (fd < 0) return neg_errno();
    uint8_t  mode = SPI_MODE_0;
    uint32_t hz   = cfg->spi_hz ? cfg->spi_hz : CC1101_SPI_HZ;
    if (ioctl(fd, SPI_IOC_WR_MODE, &mode) != 0 ||
        ioctl(fd, SPI_IOC_WR_MAX_SPEED_HZ, &hz) != 0) {
        int rc = neg_errno();
        close(fd);
        return rc;
    }
    dev->spi_fd = fd;

    if (cfg->sw1_pin >= 0 || cfg->sw2_pin >= 0 || cfg->gdo0_pin > 0) {
        dev->gpio_fd = open("/dev/gpiochip0", O_RDWR);
        if (dev->gpio_fd < 0) {
            int rc = neg_errno();
            cc1101_close(dev);
            return rc;
        }
        dev->sw1_pin = cfg->sw1_pin;
        dev->sw2_pin = cfg->sw2_pin;
    }

    /* Bind the TX data line only when it is wired: a receive-only caller that
     * left gdo0_pin zero keeps set_data NULL, so cc1101_transmit_raw() reports
     * -ENOTSUP rather than keying a pin it does not own. */
    if (cfg->gdo0_pin > 0) {
        dev->gdo0_pin = cfg->gdo0_pin;
        uint32_t offset = (uint32_t)dev->gdo0_pin;
        uint64_t flags  = GPIO_V2_LINE_FLAG_OUTPUT;
        dev->gdo0_fd = gpio_v2_request(dev->gpio_fd, &offset, 1, &flags, 0, "libcc1101");
        if (dev->gdo0_fd < 0) {
            int rc = neg_errno();
            cc1101_close(dev);
            return rc;
        }
        dev->tp.set_data = fd_set_data;
    }
    return 0;
}

int cc1101_rf_switch(cc1101_t *dev, int sw1, int sw2)
{
    if (!dev) return -EINVAL;
    if (dev->gpio_fd < 0) return -ENODEV;

    uint32_t offsets[2];
    uint64_t flags[2] = { GPIO_V2_LINE_FLAG_OUTPUT, GPIO_V2_LINE_FLAG_OUTPUT };
    uint64_t bits = 0;
    unsigned n = 0;
    if (dev->sw1_pin >= 0) { offsets[n] = (uint32_t)dev->sw1_pin; bits |= (uint64_t)(sw1 != 0) << n; n++; }
    if (dev->sw2_pin >= 0) { offsets[n] = (uint32_t)dev->sw2_pin; bits |= (uint64_t)(sw2 != 0) << n; n++; }
    if (n == 0) return 0;

    if (dev->sw_fd < 0) {
        dev->sw_fd = gpio_v2_request(dev->gpio_fd, offsets, n, flags, bits, "libcc1101");
        return dev->sw_fd < 0 ? neg_errno() : 0;
    }
    return gpio_v2_set(dev->sw_fd, (1ULL << n) - 1, bits) == 0 ? 0 : neg_errno();
}

void cc1101_close(cc1101_t *dev)
{
    if (!dev) return;
    if (dev->gdo0_fd >= 0) close(dev->gdo0_fd);
    if (dev->sw_fd >= 0) close(dev->sw_fd);
    if (dev->gpio_fd >= 0) close(dev->gpio_fd);
    if (dev->spi_fd >= 0) close(dev->spi_fd);
    dev->gdo0_fd = -1;
    dev->sw_fd   = -1;
    dev->gpio_fd = -1;
    dev->spi_fd  = -1;
}
