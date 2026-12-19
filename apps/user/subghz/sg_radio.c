/*
 * subghz — the radio side: antenna switch, the transmit through /dev/lirc1 and
 * the receive with its RSSI gate.
 *
 * Receive puts the chip in async mode with the demodulated data on GDO2; the
 * kernel's RMT measures the pulse widths on /dev/lirc1 (ADR 071). With no
 * carrier that output is noise, so the app polls the chip's RSSI and keeps words
 * only while it is at or above the threshold (sub_gate); the rest is drained and
 * dropped. Transmit writes the whole sample array to /dev/lirc1 opened for
 * writing: the kernel's RMT keys GDO0 with 1 us ticks, so the timing does not
 * depend on this task.
 *
 * The frequency a transmission goes out on is shown before it is sent. The
 * CC1101 is an OOK / 2-FSK transceiver, not a LoRa or Meshtastic radio. Local
 * radio rules are the operator's responsibility.
 */

#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "duneos/lirc_ioctl.h"
#include "sg.h"

/* The CC1101 stays in TX for its calibration before the data line is keyed. */
#define TX_CAL_US 3000u

/* PATABLE bytes at the data sheet's table points (SWRS061 table 39, TI DN013):
 * -10 dBm and -30 dBm for the 315/433 MHz matching and for the 868/915 MHz one. */
#define PA_LOW_433    0x34
#define PA_LOWEST_433 0x12
#define PA_LOW_868    0x27
#define PA_LOWEST_868 0x03

#define BAND_433_MAX_HZ 700000000u
#define BAND_868_MAX_HZ 900000000u

settings_t g_set = { TXP_PRESET, PRESET_DEFAULT };

void sg_say(const char *fmt, ...)
{
    char buf[160];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    if (n > 0) write(STDOUT_FILENO, buf, (size_t)n);
}

int sg_neg_errno(void)
{
    return errno ? -errno : -EIO;
}

uint32_t sg_now_us(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint32_t)((uint64_t)ts.tv_sec * US_PER_S + (uint64_t)ts.tv_nsec / US_PER_MS);
}

uint32_t sg_now_ms(void)
{
    return sg_now_us() / US_PER_MS;
}

uint8_t sg_power_byte(txp_t choice, uint32_t hz)
{
    bool low_band = hz < BAND_433_MAX_HZ;
    switch (choice) {
    case TXP_LOW:    return low_band ? PA_LOW_433 : PA_LOW_868;
    case TXP_LOWEST: return low_band ? PA_LOWEST_433 : PA_LOWEST_868;
    default:         return 0;
    }
}

const char *sg_power_label(txp_t choice)
{
    switch (choice) {
    case TXP_LOW:    return "Low -10 dBm";
    case TXP_LOWEST: return "Lowest -30 dBm";
    default:         return "Preset default";
    }
}

/* Antenna-switch levels for a frequency's band, from whatever the board
 * declares. Returns 0 and fills the sw1/sw2 outputs, or -1 when no table
 * applies. */
int sg_band_switch(uint32_t hz, int *sw1, int *sw2)
{
    (void)hz; (void)sw1; (void)sw2;
#if defined(DUNEOS_RADIO_RFSW_315_SW1)
    if (hz < 390000000u) { *sw1 = DUNEOS_RADIO_RFSW_315_SW1; *sw2 = DUNEOS_RADIO_RFSW_315_SW2; return 0; }
#endif
#if defined(DUNEOS_RADIO_RFSW_433_SW1)
    if (hz < BAND_433_MAX_HZ) { *sw1 = DUNEOS_RADIO_RFSW_433_SW1; *sw2 = DUNEOS_RADIO_RFSW_433_SW2; return 0; }
#endif
#if defined(DUNEOS_RADIO_RFSW_868_SW1)
    if (hz < BAND_868_MAX_HZ) { *sw1 = DUNEOS_RADIO_RFSW_868_SW1; *sw2 = DUNEOS_RADIO_RFSW_868_SW2; return 0; }
#endif
#if defined(DUNEOS_RADIO_RFSW_915_SW1)
    if (hz >= BAND_868_MAX_HZ) { *sw1 = DUNEOS_RADIO_RFSW_915_SW1; *sw2 = DUNEOS_RADIO_RFSW_915_SW2; return 0; }
#endif
#if defined(DUNEOS_RADIO_RFSW_868_SW1)
    { *sw1 = DUNEOS_RADIO_RFSW_868_SW1; *sw2 = DUNEOS_RADIO_RFSW_868_SW2; return 0; }
#endif
    return -1;
}

void sg_fill_cfg(cc1101_cfg_t *cfg)
{
    memset(cfg, 0, sizeof(*cfg));
    cfg->spi_dev = DUNEOS_RADIO_SPI_DEV;
    cfg->xosc_hz = DUNEOS_RADIO_XOSC_HZ;
    /* Neither direction drives GDO0 as a GPIO: receive leaves it alone and
     * transmit keys it from the kernel's RMT through /dev/lirc1. */
    cfg->gdo0_pin = 0;
#if defined(DUNEOS_RADIO_RFSW_433_SW1) || defined(DUNEOS_RADIO_RFSW_315_SW1) \
    || defined(DUNEOS_RADIO_RFSW_868_SW1) || defined(DUNEOS_RADIO_RFSW_915_SW1)
    cfg->sw1_pin = DUNEOS_RADIO_SW1_PIN;
    cfg->sw2_pin = DUNEOS_RADIO_SW2_PIN;
#else
    cfg->sw1_pin = -1;
    cfg->sw2_pin = -1;
#endif
}

bool sg_in_chip_band(uint32_t hz)
{
    uint32_t w;
    return cc1101_freq_word(DUNEOS_RADIO_XOSC_HZ, hz, &w) == 0;
}

static void samples_to_words(uint32_t *w, size_t n)
{
    int32_t *s = (int32_t *)w;
    for (size_t i = 0; i < n; i++) {
        int32_t v = s[i];
        w[i] = v >= 0 ? (LIRC_MODE2_PULSE | (uint32_t)v)
                      : (LIRC_MODE2_SPACE | (uint32_t)(-v));
    }
}

static void words_to_samples(int32_t *s, size_t n)
{
    const uint32_t *w = (const uint32_t *)s;
    for (size_t i = 0; i < n; i++) {
        uint32_t v = LIRC_VALUE(w[i]);
        s[i] = LIRC_IS_PULSE(w[i]) ? (int32_t)v : -(int32_t)v;
    }
}

int sg_transmit(const sub_meta_t *m, size_t n, uint8_t power, const char **stage,
                uint32_t *sent_us)
{
    *stage = "frequency";
    if (!sg_in_chip_band(m->frequency_hz)) return -EINVAL;

    cc1101_cfg_t cfg;
    sg_fill_cfg(&cfg);
    cc1101_t radio;
    int rc, fd = -1;
    *stage = "open";
    if ((rc = cc1101_open(&radio, &cfg)) < 0) return rc;

    int sw1, sw2;
    if (sg_band_switch(m->frequency_hz, &sw1, &sw2) == 0) {
        *stage = "rf switch";
        if ((rc = cc1101_rf_switch(&radio, sw1, sw2)) < 0) goto done;
    }
    *stage = "reset";
    if ((rc = cc1101_reset(&radio)) < 0) goto done;

    *stage = "config";
    if (m->preset == SUB_PRESET_CUSTOM) {
        cc1101_reg_t regs[CC1101_LAST_CONFIG_REG + 1];
        uint8_t pa[CC1101_PATABLE_MAX];
        size_t nr;
        if ((rc = sub_custom_decode(m, regs, sizeof(regs) / sizeof(regs[0]), &nr, pa)) < 0)
            goto done;
        rc = cc1101_config_custom_tx(&radio, regs, nr, pa);
    } else {
        rc = cc1101_config_tx_preset(&radio, sub_preset_rx(m->preset), power);
    }
    if (rc < 0) goto done;
    *stage = "freq";
    if ((rc = cc1101_set_freq(&radio, m->frequency_hz)) < 0) goto done;

    /* The RMT claims GDO0 (low) when the node opens; the chip then enters TX
     * with the data line idle. */
    *stage = "transmit node";
    fd = open(DUNEOS_RADIO_RX_DEV, O_WRONLY);
    if (fd < 0) { rc = sg_neg_errno(); goto done; }
    *stage = "tx";
    if ((rc = cc1101_strobe(&radio, CC1101_STX)) < 0) goto done;
    usleep(TX_CAL_US);

    samples_to_words((uint32_t *)g_b->samples, n);
    uint32_t t0 = sg_now_us();
    ssize_t w = write(fd, g_b->samples, n * sizeof(uint32_t));
    uint32_t t1 = sg_now_us();
    rc = w < 0 ? sg_neg_errno() : 0;
    words_to_samples(g_b->samples, n);
    if (sent_us) *sent_us = t1 - t0;
done:
    if (fd >= 0) close(fd);
    cc1101_strobe(&radio, CC1101_SIDLE);
    cc1101_close(&radio);
    return rc;
}

/* ----- receive ----------------------------------------------------------- */

/* Configures the chip for async receive on `hz`, then opens the capture node
 * so the first sample is the first thing heard after the chip is listening. */
int rx_begin(rx_t *rx, uint32_t hz, sub_preset_t preset, const char **stage)
{
    cc1101_cfg_t cfg;
    sg_fill_cfg(&cfg);
    memset(&rx->gate, 0, sizeof(rx->gate));
    rx->fd = -1;
    rx->hz = hz;
    rx->ring_overflows = 0;
    rx->words = 0;
    rx->rssi_dbm = -128;
    int rc;
    *stage = "frequency";
    if (!sg_in_chip_band(hz)) return -EINVAL;
    *stage = "open";
    if ((rc = cc1101_open(&rx->radio, &cfg)) < 0) return rc;

    int sw1, sw2;
    if (sg_band_switch(hz, &sw1, &sw2) == 0) {
        *stage = "rf switch";
        if ((rc = cc1101_rf_switch(&rx->radio, sw1, sw2)) < 0) goto fail;
    }
    *stage = "reset";
    if ((rc = cc1101_reset(&rx->radio)) < 0) goto fail;
    *stage = "config";
    if (preset >= SUB_PRESET_COUNT) { rc = -ENOTSUP; goto fail; }
    if ((rc = cc1101_config_rx_async(&rx->radio, sub_preset_rx(preset), hz)) < 0) goto fail;

    *stage = "capture node";
    rx->fd = open(DUNEOS_RADIO_RX_DEV, O_RDONLY | O_NONBLOCK);
    if (rx->fd < 0) { rc = sg_neg_errno(); goto fail; }

    sub_cap_init(&rx->cap, g_b->samples, SUB_MAX_SAMPLES);
    rx->gated = false;
    return 0;
fail:
    cc1101_strobe(&rx->radio, CC1101_SIDLE);
    cc1101_close(&rx->radio);
    return rc;
}

void rx_end(rx_t *rx)
{
    if (rx->fd >= 0) close(rx->fd);
    rx->fd = -1;
    cc1101_strobe(&rx->radio, CC1101_SIDLE);
    cc1101_close(&rx->radio);
}

/* Moves a running receiver to another frequency: idle, new frequency word and
 * antenna switch, receive again (the chip recalibrates on the IDLE to RX move). */
int rx_retune(rx_t *rx, uint32_t hz)
{
    int rc, sw1, sw2;
    if ((rc = cc1101_strobe(&rx->radio, CC1101_SIDLE)) < 0) return rc;
    if (sg_band_switch(hz, &sw1, &sw2) == 0 &&
        (rc = cc1101_rf_switch(&rx->radio, sw1, sw2)) < 0)
        return rc;
    if ((rc = cc1101_set_freq(&rx->radio, hz)) < 0) return rc;
    if ((rc = cc1101_strobe(&rx->radio, CC1101_SRX)) < 0) return rc;
    rx->hz = hz;
    return 0;
}

/* A missed poll (the SPI bus is busy with the panel) keeps the last reading and
 * returns false. */
bool rx_poll_rssi(rx_t *rx)
{
    uint8_t raw;
    if (cc1101_read_rssi_raw(&rx->radio, &raw) != 0) return false;
    rx->rssi_dbm = cc1101_rssi_dbm(raw);
    if (rx->gated) sub_gate_poll(&rx->gate, rx->rssi_dbm);
    return true;
}

/* Moves every queued word to the converter (through the gate when armed);
 * stops reading once the sample array is full. */
void rx_drain(rx_t *rx)
{
    uint32_t w[DRAIN_WORDS];
    uint32_t kept[GATE_OUT_WORDS];
    while (rx->cap.status == SUB_CAP_MORE) {
        ssize_t got = read(rx->fd, w, sizeof(w));
        if (got <= 0) break;
        size_t n = (size_t)got / sizeof(w[0]);
        rx->words += (unsigned)n;
        for (size_t i = 0; i < n; i++)
            if (LIRC_IS_OVERFLOW(w[i])) rx->ring_overflows++;
        if (rx->gated) {
            size_t k = sub_gate_filter(&rx->gate, w, n, kept, GATE_OUT_WORDS);
            sub_cap_feed(&rx->cap, kept, k);
        } else {
            sub_cap_feed(&rx->cap, w, n);
        }
    }
}
