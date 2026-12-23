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
 *   - cc1101_open() supplies the production transport: /dev/spidev<B>.<C> for the
 *     chip, /dev/gpiochip0 for the antenna switch.
 *
 * Board facts (device path, CS, crystal, RF-switch levels) are not read
 * here: the caller passes them from <duneos/board.h> (DUNEOS_RADIO_*), so
 * this file never depends on a generated header.
 *
 * Receive (SUBGHZ-03): cc1101_config_rx_async() puts the demodulated data on
 * GDO2; the kernel captures its pulse widths on /dev/lirc1 (ADR 071).
 *
 * Transmit (SUBGHZ-02): an OOK / 2-FSK async raw-timing path over the same
 * injected transport. cc1101_config_tx() programs the modulation and PATABLE,
 * cc1101_transmit_raw() keys an array of signed microsecond durations out on
 * the modulator data line (GDO0), and the strobe whitelist now admits STX and
 * SFTX. Capturing the demodulated data on GDO2 is the kernel's
 * (ADR 071), not this library's. Driving GDO0 as a data line toggles it from a userspace task, so
 * the µs timing is subject to preemption — the known replay-fidelity risk.
 *
 * This library stays entirely userspace (ADR 009): it is linked into the
 * .dap, speaks the chip protocol over /dev/spidev<B>.<C> and /dev/gpiochip0, and adds
 * no exported kernel symbol and no ABI struct. Transmit does not change
 * DUNEOS_ABI_VERSION.
 *
 * Errors follow ADR 001: 0 on success, -errno on failure.
 */

#include <stddef.h>
#include <stdint.h>

/* Configuration registers */
#define CC1101_IOCFG2    0x00
#define CC1101_IOCFG0    0x02
#define CC1101_PKTCTRL0  0x08
#define CC1101_FSCTRL1   0x0B
#define CC1101_FREQ2     0x0D
#define CC1101_FREQ1     0x0E
#define CC1101_FREQ0     0x0F
#define CC1101_MDMCFG4   0x10
#define CC1101_MDMCFG3   0x11
#define CC1101_MDMCFG2   0x12
#define CC1101_DEVIATN   0x15
#define CC1101_MCSM0     0x18
#define CC1101_AGCCTRL2  0x1B
#define CC1101_AGCCTRL1  0x1C
#define CC1101_AGCCTRL0  0x1D
#define CC1101_FREND0    0x22

/* Last configuration register: a register pair of a preset may not go past it. */
#define CC1101_LAST_CONFIG_REG 0x2E

/* Status registers, reached only with the burst bit set */
#define CC1101_PARTNUM   0x30
#define CC1101_VERSION   0x31
#define CC1101_RSSI      0x34
#define CC1101_MARCSTATE 0x35

/* PATABLE (power ramp) and TX FIFO — written only through their own helpers,
 * never reached by the configuration-register burst. */
#define CC1101_PATABLE   0x3E
#define CC1101_TXFIFO    0x3F

/* Command strobes — receive subset plus the transmit pair; cc1101_strobe()
 * refuses everything outside this set. */
#define CC1101_SRES      0x30
#define CC1101_SCAL      0x33
#define CC1101_SRX       0x34
#define CC1101_STX       0x35
#define CC1101_SIDLE     0x36
#define CC1101_SFRX      0x3A
#define CC1101_SFTX      0x3B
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

/* PATABLE holds up to eight power-ramp bytes. */
#define CC1101_PATABLE_MAX 8

/* Modulation for the async raw-timing transmit path. */
typedef enum {
    CC1101_MOD_OOK = 0,   /* ASK/OOK — carrier on for a high sample */
    CC1101_MOD_2FSK,      /* 2-FSK — the sample's sign picks the deviation */
} cc1101_mod_t;

/* IOCFG2 (GDO2) signal selections used by the async receive path. */
#define CC1101_IOCFG2_SERIAL_DATA 0x0D  /* demodulated serial data */
#define CC1101_IOCFG2_FORCE_LOW   0x2F  /* hardwired to 0 */
#define CC1101_IOCFG2_FORCE_HIGH  0x6F  /* hardwired to 0, inverted: 1 */

/* The receive presets, in the order of sub_preset_t (sub_file.h): the filter
 * bandwidth of the two OOK presets, the deviation of the two 2-FSK ones. */
typedef enum {
    CC1101_RX_OOK_270 = 0,
    CC1101_RX_OOK_650,
    CC1101_RX_2FSK_238,
    CC1101_RX_2FSK_476,
    CC1101_RX_PRESET_COUNT,
} cc1101_rx_preset_t;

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
    /* Drive the async-TX modulator data line (GDO0) to `level`. NULL on a
     * receive-only transport, where cc1101_transmit_raw() returns -ENOTSUP.
     * Appended after ctx so the three-field positional initialisers of the
     * RX code keep compiling with set_data left NULL. */
    void (*set_data)(void *ctx, int level);
} cc1101_transport_t;

typedef struct {
    const char *spi_dev;      /* "/dev/spidev1.0": the chip-select is the node's */
    uint32_t    spi_hz;       /* 0 → CC1101_SPI_HZ */
    uint32_t    xosc_hz;      /* 0 → CC1101_DEFAULT_XOSC_HZ */
    int         sw1_pin;      /* antenna switch, -1 = not wired */
    int         sw2_pin;
    /* Async-TX modulator data line. <=0 means TX is not wired (GDO0 is pin 3
     * on the T-Embed and never 0), so a receive-only caller that leaves this
     * zero-initialised gets no TX setup. */
    int         gdo0_pin;
} cc1101_cfg_t;

/* Below both the single-access (10 MHz) and burst (6.5 MHz) SPI limits. */
#define CC1101_SPI_HZ 5000000u

typedef struct {
    cc1101_transport_t tp;
    uint32_t           xosc_hz;
    uint8_t            status;     /* status byte of the last access */
    int                spi_fd;     /* production transport only, else -1 */
    int                gpio_fd;    /* /dev/gpiochip0, else -1 */
    int                gdo0_fd;    /* line request of the data line, else -1 */
    int                sw_fd;      /* line request of the RF switch lines, else -1 */
    int                sw1_pin, sw2_pin;
    int                gdo0_pin;   /* async-TX data line, <=0 = not wired */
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

/* Receive-only setup for an RSSI sweep: ASK/OOK, 16/16 sync, ~58 kHz RX
 * filter, calibration on every IDLE→RX. IOCFG0 (GDO0, an ESP32-S3 strapping
 * pin on the T-Embed) is left at its reset value. */
int cc1101_config_rssi_scan(cc1101_t *dev);

/* One sweep point: IDLE, retune, RX, wait for RX state and RSSI to settle,
 * read RSSI. Returns dBm through *dbm. */
int cc1101_measure(cc1101_t *dev, uint32_t hz, int *dbm);

/* ----- transmit (OOK / 2-FSK async raw timing) --------------------------- */

/* Write `n` (1..CC1101_PATABLE_MAX) power-ramp bytes from index 0. The chip
 * must be IDLE. Reaches PATABLE (0x3E), outside the configuration-burst range,
 * through its own access. */
int cc1101_write_patable(cc1101_t *dev, const uint8_t *table, size_t n);

/* Write `n` (1..CC1101_BURST_MAX) bytes into the TX FIFO (0x3F). Not used by
 * the raw-timing path (which keys the data line directly); provided for a
 * future packetised sender and pinned by the host test. */
int cc1101_write_fifo(cc1101_t *dev, const uint8_t *buf, size_t n);

/* Program the modulator for async-serial raw transmit: IOCFG0 high-Z so the
 * MCU owns GDO0, PKTCTRL0 async-serial, MDMCFG2 for `mod`, DEVIATN for 2-FSK,
 * FREND0 PA_POWER, autocal on IDLE→TX. PATABLE is set from `power`: for OOK
 * {0x00, power} so a low sample is carrier-off; for 2-FSK {power}. The chip
 * must be IDLE. */
int cc1101_config_tx(cc1101_t *dev, cc1101_mod_t mod, uint8_t power);

/* Key `n` signed microsecond durations out on the modulator data line: a
 * non-negative sample drives the line high for that many µs (carrier on in
 * OOK), a negative sample drives it low for its magnitude. Strobes SIDLE,
 * SFTX, STX around the burst and SIDLE after. Returns -ENOTSUP when the
 * transport has no data line, -EINVAL on a bad argument. Transmits once; the
 * caller sequences repeats. The per-sample wait uses the transport delay, so
 * timing accuracy is the transport's (the userspace jitter risk). */
int cc1101_transmit_raw(cc1101_t *dev, const int32_t *durations_us, size_t n);

/* ----- receive (async serial on GDO2, SUBGHZ-03) ------------------------- */

/* A configuration register and the value it takes. */
typedef struct {
    uint8_t addr;
    uint8_t val;
} cc1101_reg_t;

/* The full register set and PATABLE of a preset, the asynchronous-serial
 * configuration of that modulation (see libcc1101.c for the source). -EINVAL
 * for an out-of-range preset. Any out pointer may be NULL. */
int cc1101_preset_regs(cc1101_rx_preset_t preset, const cc1101_reg_t **regs,
                       size_t *n, const uint8_t **patable);

/* Write `n` pairs in order, then the 8 PATABLE bytes. A pair above
 * CC1101_LAST_CONFIG_REG is refused with -EINVAL before anything is written. */
int cc1101_load_regs(cc1101_t *dev, const cc1101_reg_t *regs, size_t n,
                     const uint8_t patable[CC1101_PATABLE_MAX]);

/* Program the demodulator for raw capture: strobe SIDLE, load the full register
 * set and PATABLE of `preset`, then put the demodulated data on GDO2 (IOCFG2
 * serial data output) and release GDO0 (high-Z), tune `hz` and strobe SRX. The
 * chip must be IDLE (cc1101_reset leaves it so); an out-of-range preset or an
 * out-of-band `hz` returns -EINVAL with no register written. */
int cc1101_config_rx_async(cc1101_t *dev, cc1101_rx_preset_t preset, uint32_t hz);

/* The same for a file's own register pairs (a Custom preset): exactly its
 * pairs and PATABLE, then the GDO2 / GDO0 pin map and the tuning. */
int cc1101_config_custom_rx(cc1101_t *dev, const cc1101_reg_t *regs, size_t n,
                            const uint8_t patable[CC1101_PATABLE_MAX], uint32_t hz);

/* Program the modulator for transmit: strobe SIDLE, load the full register set
 * and PATABLE of `preset`. `power` replaces the on-level PATABLE byte (index 1
 * for OOK, 0 for 2-FSK); 0 keeps the preset's own. The 2-FSK deviation is the
 * preset's. The caller tunes, strobes STX and keys the data line (the RMT of
 * /dev/lirc1, or cc1101_transmit_raw as a fallback). */
int cc1101_config_tx_preset(cc1101_t *dev, cc1101_rx_preset_t preset, uint8_t power);

/* A Custom preset: exactly its pairs and PATABLE after SIDLE. */
int cc1101_config_custom_tx(cc1101_t *dev, const cc1101_reg_t *regs, size_t n,
                            const uint8_t patable[CC1101_PATABLE_MAX]);

/* Force GDO2 to a constant level through IOCFG2 — the self-test's way of
 * driving the receive pin without a transmitter. cc1101_config_rx_async()
 * restores the serial data output. */
int cc1101_force_gdo2(cc1101_t *dev, int level);

/* ----- production transport (/dev/spidev<B>.<C> + /dev/gpiochip0) ----------------- */

/* Open the node at mode 0, cfg->spi_hz, and the gpiochip when a
 * switch pin or the TX data line is wired. A wired cfg->gdo0_pin is set to a
 * low output and bound as the transport's async-TX data line. Does not reset
 * the chip. */
int cc1101_open(cc1101_t *dev, const cc1101_cfg_t *cfg);

/* Drive the antenna switch to the given levels. -ENODEV when not wired. */
int cc1101_rf_switch(cc1101_t *dev, int sw1, int sw2);

void cc1101_close(cc1101_t *dev);
