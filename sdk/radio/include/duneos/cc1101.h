#pragma once

/*
 * libcc1101 — TI CC1101 sub-GHz transceiver, receive side, from userspace.
 *
 * Reference: TI CC1101 data sheet SWRS061 (SPI interface, RSSI, frequency
 * programming, register map); CC1101 errata SWRZ020 (SPI read
 * synchronisation of status registers).
 *
 * Two layers in one file, separable on purpose:
 *   - the framing, frequency and RSSI maths run over an injected transport
 *     (cc1101_transport_t) and touch no fd, so they are host-compiled and
 *     host-tested against a fake transport;
 *   - cc1101_open() supplies the production transport: /dev/spi-N for the
 *     chip, /dev/gpiochip0 for the antenna switch.
 *
 * Board facts (device path, CS, crystal, RF-switch levels) are not read
 * here: the caller passes them from <duneos/board.h> (DUNEOS_RADIO_*), so
 * this file never depends on a generated header.
 *
 * Receive only. There is no transmit strobe, no TX FIFO access and no
 * GDO interrupt path in this library.
 *
 * Errors follow ADR 001: 0 on success, -errno on failure.
 */

#include <stddef.h>
#include <stdint.h>

/* Configuration registers */
#define CC1101_IOCFG0    0x02
#define CC1101_FSCTRL1   0x0B
#define CC1101_FREQ2     0x0D
#define CC1101_FREQ1     0x0E
#define CC1101_FREQ0     0x0F
#define CC1101_MDMCFG4   0x10
#define CC1101_MDMCFG2   0x12
#define CC1101_MCSM0     0x18

/* Status registers, reached only with the burst bit set */
#define CC1101_PARTNUM   0x30
#define CC1101_VERSION   0x31
#define CC1101_RSSI      0x34
#define CC1101_MARCSTATE 0x35

/* Command strobes — the receive-side subset; cc1101_strobe() refuses others */
#define CC1101_SRES      0x30
#define CC1101_SCAL      0x33
#define CC1101_SRX       0x34
#define CC1101_SIDLE     0x36
#define CC1101_SFRX      0x3A
#define CC1101_SNOP      0x3D

/* Header byte: bit 7 read, bit 6 burst, bits 5:0 address */
#define CC1101_READ      0x80
#define CC1101_BURST     0x40

/* Status byte, clocked out during every header byte */
#define CC1101_STATUS_CHIP_RDYN 0x80

#define CC1101_MARCSTATE_IDLE 0x01
#define CC1101_MARCSTATE_RX   0x0D

/* Data-sheet RSSI_offset, typical across data rates */
#define CC1101_RSSI_OFFSET 74

#define CC1101_DEFAULT_XOSC_HZ 26000000u

/* Longest burst a single access may carry (the 64-byte FIFO). */
#define CC1101_BURST_MAX 64

/* Retries of an access whose status byte still reports CHIP_RDYn, and of
 * an RSSI read whose two consecutive samples disagree. */
#define CC1101_RDY_RETRIES  8
#define CC1101_RSSI_TRIES   4

/*
 * The SPI transport. `xfer` clocks `len` bytes full-duplex with CS held
 * asserted for the whole transfer — a header and its data are one call.
 * Returns 0 or -errno. `delay_us` waits at least `us` microseconds.
 */
typedef struct {
    int  (*xfer)(void *ctx, const uint8_t *tx, uint8_t *rx, size_t len);
    void (*delay_us)(void *ctx, uint32_t us);
    void  *ctx;
} cc1101_transport_t;

typedef struct {
    const char *spi_dev;      /* "/dev/spi-1" */
    int         cs_pin;
    uint32_t    spi_hz;       /* 0 → CC1101_SPI_HZ */
    uint32_t    xosc_hz;      /* 0 → CC1101_DEFAULT_XOSC_HZ */
    int         sw1_pin;      /* antenna switch, -1 = not wired */
    int         sw2_pin;
} cc1101_cfg_t;

/* Below both the single-access (10 MHz) and burst (6.5 MHz) SPI limits. */
#define CC1101_SPI_HZ 5000000u

typedef struct {
    cc1101_transport_t tp;
    uint32_t           xosc_hz;
    uint8_t            status;     /* status byte of the last access */
    int                spi_fd;     /* production transport only, else -1 */
    int                gpio_fd;
    int                sw1_pin, sw2_pin;
} cc1101_t;

/* ----- transport-agnostic core ------------------------------------------- */

/* Bind a device to a transport. xosc_hz 0 selects 26 MHz. No bus traffic. */
void cc1101_init(cc1101_t *dev, const cc1101_transport_t *tp, uint32_t xosc_hz);

/* Every access below retries while the returned status byte carries
 * CHIP_RDYn (the crystal is not yet stable, or the chip is in SLEEP/XOFF)
 * and gives up with -EBUSY after CC1101_RDY_RETRIES. */
int cc1101_strobe(cc1101_t *dev, uint8_t cmd);
int cc1101_read_reg(cc1101_t *dev, uint8_t addr, uint8_t *val);
int cc1101_write_reg(cc1101_t *dev, uint8_t addr, uint8_t val);
/* A burst must stay within the configuration registers 0x00-0x2E. */
int cc1101_read_burst(cc1101_t *dev, uint8_t addr, uint8_t *buf, size_t n);
int cc1101_write_burst(cc1101_t *dev, uint8_t addr, const uint8_t *buf, size_t n);
int cc1101_read_status(cc1101_t *dev, uint8_t addr, uint8_t *val);

/* SRES, then wait for the crystal: a fixed 1 ms, then SNOP until the status
 * byte drops CHIP_RDYn (bounded, -EBUSY). */
int cc1101_reset(cc1101_t *dev);

int cc1101_read_ids(cc1101_t *dev, uint8_t *partnum, uint8_t *version);

/* RSSI with the errata's read synchronisation: the register is sampled until
 * two consecutive reads agree, at most CC1101_RSSI_TRIES times; -EAGAIN when
 * they never do. */
int cc1101_read_rssi_raw(cc1101_t *dev, uint8_t *raw);

/* Frequency word = round(hz * 2^16 / xosc_hz). -EINVAL when `hz` is outside
 * the chip's bands (300-348, 387-464, 779-928 MHz). */
int cc1101_freq_word(uint32_t xosc_hz, uint32_t hz, uint32_t *word);
uint32_t cc1101_word_to_hz(uint32_t xosc_hz, uint32_t word);

/* Write FREQ2/1/0 in one burst. The chip must be IDLE. */
int cc1101_set_freq(cc1101_t *dev, uint32_t hz);

/* Raw RSSI register to whole dBm: two's complement in half-dB steps,
 * minus RSSI_offset. An odd raw value is a half dB; it is rounded toward
 * minus infinity, so the result never reports more power than was measured. */
int cc1101_rssi_dbm(uint8_t raw);

/* Receive-only setup for an RSSI sweep: ASK/OOK, no sync word, ~58 kHz RX
 * filter, calibration on every IDLE→RX. IOCFG0 (GDO0, an ESP32-S3 strapping
 * pin on the T-Embed) is left at its reset value. */
int cc1101_config_rssi_scan(cc1101_t *dev);

/* One sweep point: IDLE, retune, RX, wait for RX state and RSSI to settle,
 * read RSSI. Returns dBm through *dbm. */
int cc1101_measure(cc1101_t *dev, uint32_t hz, int *dbm);

/* ----- production transport (/dev/spi-N + /dev/gpiochip0) ----------------- */

/* Open the bus at mode 0, cfg->spi_hz, on cfg->cs_pin, and the gpiochip when
 * a switch pin is wired. Does not reset the chip. */
int cc1101_open(cc1101_t *dev, const cc1101_cfg_t *cfg);

/* Drive the antenna switch to the given levels. -ENODEV when not wired. */
int cc1101_rf_switch(cc1101_t *dev, int sw1, int sw2);

void cc1101_close(cc1101_t *dev);
