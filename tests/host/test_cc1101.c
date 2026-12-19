/*
 * test_cc1101 — the shipped sdk/radio/libcc1101.c against a fake transport.
 *
 * Every expected byte below comes from the TI CC1101 data sheet (SWRS061):
 * header = R/W bit 7 | burst bit 6 | address, status registers 0x30-0x3D read
 * with the burst bit set, strobes are single header bytes.
 */

#include <errno.h>
#include <stdint.h>
#include <string.h>

#include "duneos/cc1101.h"
#include "tassert.h"

#define MAX_XFERS 64
#define MAX_LEN   (CC1101_BURST_MAX + 1)

typedef struct {
    int     n;                      /* transfers recorded */
    size_t  len[MAX_XFERS];
    uint8_t tx[MAX_XFERS][MAX_LEN];

    /* What the chip answers: status byte per transfer (cycled when the
     * script runs out), and the data bytes after it. */
    uint8_t status[16];
    int     n_status;
    uint8_t data[16][MAX_LEN];      /* data for transfer i (cycled), rx[1..] */
    int     n_data;
    int     delays;
    uint32_t delay_total;

    /* TX side: the modulator data-line toggles and the per-delay log. */
    uint8_t  data_lvl[64];
    int      data_n;
    uint32_t dly[64];
    int      dly_n;
} fake_t;

static int fake_xfer(void *ctx, const uint8_t *tx, uint8_t *rx, size_t len)
{
    fake_t *f = ctx;
    if (f->n < MAX_XFERS) {
        f->len[f->n] = len;
        memcpy(f->tx[f->n], tx, len < MAX_LEN ? len : MAX_LEN);
    }
    int i = f->n++;
    rx[0] = f->n_status ? f->status[i < f->n_status ? i : f->n_status - 1] : 0x0F;
    for (size_t k = 1; k < len; k++)
        rx[k] = f->n_data ? f->data[i < f->n_data ? i : f->n_data - 1][k] : 0;
    return 0;
}

static void fake_delay(void *ctx, uint32_t us)
{
    fake_t *f = ctx;
    f->delays++;
    f->delay_total += us;
    if (f->dly_n < (int)(sizeof(f->dly) / sizeof(f->dly[0])))
        f->dly[f->dly_n++] = us;
}

static void fake_set_data(void *ctx, int level)
{
    fake_t *f = ctx;
    if (f->data_n < (int)sizeof(f->data_lvl))
        f->data_lvl[f->data_n++] = (uint8_t)(level ? 1 : 0);
}

static void setup(cc1101_t *dev, fake_t *f)
{
    memset(f, 0, sizeof(*f));
    cc1101_transport_t tp = { fake_xfer, fake_delay, f, NULL };
    cc1101_init(dev, &tp, 0);
}

/* A transport that also carries the async-TX data line. */
static void setup_tx(cc1101_t *dev, fake_t *f)
{
    memset(f, 0, sizeof(*f));
    cc1101_transport_t tp = { fake_xfer, fake_delay, f, fake_set_data };
    cc1101_init(dev, &tp, 0);
}

static void test_framing(void)
{
    cc1101_t dev;
    fake_t f;
    uint8_t v, buf[3];

    setup(&dev, &f);
    CHECK_INT(cc1101_read_reg(&dev, CC1101_FREQ2, &v), 0);
    CHECK_INT(f.n, 1);
    CHECK_INT(f.len[0], 2);
    CHECK_INT(f.tx[0][0], 0x8D);

    setup(&dev, &f);
    f.n_data = 1;
    f.data[0][1] = 0x10; f.data[0][2] = 0xB0; f.data[0][3] = 0x71;
    CHECK_INT(cc1101_read_burst(&dev, CC1101_FREQ2, buf, 3), 0);
    CHECK_INT(f.n, 1);
    CHECK_INT(f.len[0], 4);
    CHECK_INT(f.tx[0][0], 0xCD);
    CHECK_INT(buf[0], 0x10);
    CHECK_INT(buf[1], 0xB0);
    CHECK_INT(buf[2], 0x71);

    setup(&dev, &f);
    CHECK_INT(cc1101_write_reg(&dev, CC1101_FREQ2, 0x10), 0);
    CHECK_INT(f.len[0], 2);
    CHECK_INT(f.tx[0][0], 0x0D);
    CHECK_INT(f.tx[0][1], 0x10);

    setup(&dev, &f);
    uint8_t w[5] = { 1, 2, 3, 4, 5 };
    CHECK_INT(cc1101_write_burst(&dev, CC1101_FREQ2, w, sizeof(w)), 0);
    CHECK_INT(f.n, 1);
    CHECK_INT(f.len[0], sizeof(w) + 1);
    CHECK_INT(f.tx[0][0], 0x4D);
    CHECK(memcmp(&f.tx[0][1], w, sizeof(w)) == 0);

    setup(&dev, &f);
    CHECK_INT(cc1101_read_status(&dev, CC1101_PARTNUM, &v), 0);
    CHECK_INT(cc1101_read_status(&dev, CC1101_VERSION, &v), 0);
    CHECK_INT(cc1101_read_status(&dev, CC1101_RSSI, &v), 0);
    CHECK_INT(f.tx[0][0], 0xF0);
    CHECK_INT(f.tx[1][0], 0xF1);
    CHECK_INT(f.tx[2][0], 0xF4);
    CHECK_INT(f.len[2], 2);

    setup(&dev, &f);
    CHECK_INT(cc1101_strobe(&dev, CC1101_SRES), 0);
    CHECK_INT(cc1101_strobe(&dev, CC1101_SRX), 0);
    CHECK_INT(cc1101_strobe(&dev, CC1101_SIDLE), 0);
    CHECK_INT(f.n, 3);
    CHECK_INT(f.len[0], 1); CHECK_INT(f.tx[0][0], 0x30);
    CHECK_INT(f.len[1], 1); CHECK_INT(f.tx[1][0], 0x34);
    CHECK_INT(f.len[2], 1); CHECK_INT(f.tx[2][0], 0x36);

    /* The transmit strobes STX and SFTX now reach the bus; a strobe outside
     * the whitelist (SPWD 0x39) still does not. */
    setup(&dev, &f);
    CHECK_INT(cc1101_strobe(&dev, CC1101_STX), 0);
    CHECK_INT(cc1101_strobe(&dev, CC1101_SFTX), 0);
    CHECK_INT(f.n, 2);
    CHECK_INT(f.tx[0][0], 0x35);
    CHECK_INT(f.tx[1][0], 0x3B);
    setup(&dev, &f);
    CHECK_INT(cc1101_strobe(&dev, 0x39), -EINVAL);
    CHECK_INT(cc1101_strobe(&dev, 0x3C), -EINVAL);
    CHECK_INT(f.n, 0);

    /* A status register is not a configuration register, and vice versa. */
    CHECK_INT(cc1101_read_reg(&dev, CC1101_PARTNUM, &v), -EINVAL);
    CHECK_INT(cc1101_read_status(&dev, CC1101_FREQ2, &v), -EINVAL);
    CHECK_INT(cc1101_write_burst(&dev, CC1101_FREQ2, w, CC1101_BURST_MAX + 1), -EINVAL);
    CHECK_INT(f.n, 0);

    /* A burst never auto-increments past TEST0 (0x2E) into PATABLE or the
     * TX FIFO. */
    uint8_t big[CC1101_BURST_MAX] = {0};
    CHECK_INT(cc1101_write_burst(&dev, 0x2F, big, 1), -EINVAL);
    CHECK_INT(cc1101_read_burst(&dev, 0x2F, big, 1), -EINVAL);
    CHECK_INT(cc1101_write_burst(&dev, 0x2E, big, 2), -EINVAL);
    CHECK_INT(cc1101_write_burst(&dev, 0x00, big, 0x30), -EINVAL);
    CHECK_INT(cc1101_read_burst(&dev, 0x00, big, 0x30), -EINVAL);
    CHECK_INT(cc1101_write_burst(&dev, 0x3E, big, 1), -EINVAL);
    CHECK_INT(cc1101_write_burst(&dev, 0x00, big, 0), -EINVAL);
    CHECK_INT(f.n, 0);
    CHECK_INT(cc1101_write_burst(&dev, 0x2E, big, 1), 0);
    CHECK_INT(cc1101_read_burst(&dev, 0x00, big, 0x2F), 0);
    CHECK_INT(cc1101_write_burst(&dev, 0x00, big, 0x2F), 0);
    CHECK_INT(f.n, 3);
    CHECK_INT(f.len[1], 0x30);
}

static void test_freq(void)
{
    uint32_t w = 0;
    CHECK_INT(cc1101_freq_word(26000000u, 433920000u, &w), 0);
    CHECK_INT(w, 0x10B071);
    CHECK_INT(cc1101_freq_word(26000000u, 315000000u, &w), 0);
    CHECK_INT(w, 0x0C1D8A);
    CHECK_INT(cc1101_freq_word(26000000u, 868350000u, &w), 0);
    CHECK_INT(w, 0x2165E8);

    uint32_t back = cc1101_word_to_hz(26000000u, 0x10B071);
    CHECK(back >= 433919829u && back <= 433919831u);

    CHECK_INT(cc1101_freq_word(26000000u, 500000000u, &w), -EINVAL);
    CHECK_INT(cc1101_freq_word(26000000u, 299999999u, &w), -EINVAL);
    CHECK_INT(cc1101_freq_word(26000000u, 929000000u, &w), -EINVAL);

    cc1101_t dev;
    fake_t f;
    setup(&dev, &f);
    CHECK_INT(cc1101_set_freq(&dev, 433920000u), 0);
    CHECK_INT(f.n, 1);
    CHECK_INT(f.len[0], 4);
    CHECK_INT(f.tx[0][0], 0x4D);
    CHECK_INT(f.tx[0][1], 0x10);
    CHECK_INT(f.tx[0][2], 0xB0);
    CHECK_INT(f.tx[0][3], 0x71);

    setup(&dev, &f);
    CHECK(cc1101_set_freq(&dev, 500000000u) < 0);
    CHECK_INT(f.n, 0);
}

static void test_rssi(void)
{
    CHECK_INT(cc1101_rssi_dbm(0x00), -74);
    CHECK_INT(cc1101_rssi_dbm(0x80), -138);
    CHECK_INT(cc1101_rssi_dbm(0xD0), -98);
    CHECK_INT(cc1101_rssi_dbm(0x7E), -11);
    /* Odd raw values: half a dB, rounded toward minus infinity. */
    CHECK_INT(cc1101_rssi_dbm(0xFF), -75);
    CHECK_INT(cc1101_rssi_dbm(0x01), -74);
}

static void test_chip_rdyn(void)
{
    cc1101_t dev;
    fake_t f;
    uint8_t v;

    setup(&dev, &f);
    f.n_status = 1;
    f.status[0] = 0x80;
    CHECK_INT(cc1101_read_status(&dev, CC1101_PARTNUM, &v), -EBUSY);
    CHECK_INT(f.n, CC1101_RDY_RETRIES);

    setup(&dev, &f);
    f.n_status = 3;
    f.status[0] = 0x80; f.status[1] = 0x80; f.status[2] = 0x0F;
    f.n_data = 3;
    f.data[2][1] = 0x14;
    CHECK_INT(cc1101_read_status(&dev, CC1101_VERSION, &v), 0);
    CHECK_INT(f.n, 3);
    CHECK_INT(v, 0x14);

    /* SRES, at least 1 ms for the crystal, then a status probe. */
    setup(&dev, &f);
    CHECK_INT(cc1101_reset(&dev), 0);
    CHECK_INT(f.n, 2);
    CHECK_INT(f.tx[0][0], CC1101_SRES);
    CHECK_INT(f.tx[1][0], CC1101_SNOP);
    CHECK(f.delay_total >= 1000);

    setup(&dev, &f);
    f.n_status = 1;
    f.status[0] = 0x80;
    CHECK_INT(cc1101_reset(&dev), -EBUSY);
}

static void test_rssi_sync(void)
{
    cc1101_t dev;
    fake_t f;
    uint8_t raw = 0;

    setup(&dev, &f);
    f.n_data = 3;
    f.data[0][1] = 0x10; f.data[1][1] = 0x20; f.data[2][1] = 0x20;
    CHECK_INT(cc1101_read_rssi_raw(&dev, &raw), 0);
    CHECK_INT(raw, 0x20);
    CHECK_INT(f.n, 3);

    setup(&dev, &f);
    f.n_data = CC1101_RSSI_TRIES + 2;
    for (int i = 0; i < f.n_data; i++) f.data[i][1] = (uint8_t)(0x10 + i);
    CHECK_INT(cc1101_read_rssi_raw(&dev, &raw), -EAGAIN);
    CHECK_INT(f.n, CC1101_RSSI_TRIES);
    for (int i = 0; i < f.n; i++) CHECK_INT(f.tx[i][0], 0xF4);
}

static void test_ids(void)
{
    cc1101_t dev;
    fake_t f;
    uint8_t pn = 0xAA, ver = 0;

    setup(&dev, &f);
    f.n_data = 2;
    f.data[0][1] = 0x00; f.data[1][1] = 0x14;
    CHECK_INT(cc1101_read_ids(&dev, &pn, &ver), 0);
    CHECK_INT(pn, 0x00);
    CHECK_INT(ver, 0x14);
}

/* SUBGHZ-02 AC7: the TX config, PATABLE, FIFO and raw-timing register/toggle
 * sequences, pinned at the transport. */
static void test_tx(void)
{
    cc1101_t dev;
    fake_t f;

    /* OOK config: IOCFG0 high-Z, async PKTCTRL0, ASK/OOK MDMCFG2, FREND0
     * PA_POWER=1, autocal, then PATABLE {0x00, power}. */
    setup_tx(&dev, &f);
    CHECK_INT(cc1101_config_tx(&dev, CC1101_MOD_OOK, 0xC0), 0);
    CHECK_INT(f.n, 6);
    CHECK_INT(f.tx[0][0], 0x02); CHECK_INT(f.tx[0][1], 0x2E);
    CHECK_INT(f.tx[1][0], 0x08); CHECK_INT(f.tx[1][1], 0x30);
    CHECK_INT(f.tx[2][0], 0x12); CHECK_INT(f.tx[2][1], 0x30);
    CHECK_INT(f.tx[3][0], 0x22); CHECK_INT(f.tx[3][1], 0x11);
    CHECK_INT(f.tx[4][0], 0x18); CHECK_INT(f.tx[4][1], 0x18);
    CHECK_INT(f.len[5], 3);
    CHECK_INT(f.tx[5][0], 0x7E);          /* BURST | PATABLE */
    CHECK_INT(f.tx[5][1], 0x00);
    CHECK_INT(f.tx[5][2], 0xC0);

    /* 2-FSK config: MDMCFG2 2-FSK, DEVIATN, FREND0 PA_POWER=0, PATABLE {power}. */
    setup_tx(&dev, &f);
    CHECK_INT(cc1101_config_tx(&dev, CC1101_MOD_2FSK, 0x60), 0);
    CHECK_INT(f.n, 7);
    CHECK_INT(f.tx[0][0], 0x02); CHECK_INT(f.tx[0][1], 0x2E);
    CHECK_INT(f.tx[1][0], 0x08); CHECK_INT(f.tx[1][1], 0x30);
    CHECK_INT(f.tx[2][0], 0x12); CHECK_INT(f.tx[2][1], 0x00);
    CHECK_INT(f.tx[3][0], 0x15); CHECK_INT(f.tx[3][1], 0x47);
    CHECK_INT(f.tx[4][0], 0x22); CHECK_INT(f.tx[4][1], 0x10);
    CHECK_INT(f.tx[5][0], 0x18); CHECK_INT(f.tx[5][1], 0x18);
    CHECK_INT(f.len[6], 2);
    CHECK_INT(f.tx[6][0], 0x7E);
    CHECK_INT(f.tx[6][1], 0x60);

    CHECK_INT(cc1101_config_tx(&dev, (cc1101_mod_t)7, 0x00), -EINVAL);

    /* PATABLE bounds. */
    setup_tx(&dev, &f);
    uint8_t pa[CC1101_PATABLE_MAX + 1] = {0};
    CHECK_INT(cc1101_write_patable(&dev, pa, 0), -EINVAL);
    CHECK_INT(cc1101_write_patable(&dev, pa, CC1101_PATABLE_MAX + 1), -EINVAL);
    CHECK_INT(f.n, 0);
    CHECK_INT(cc1101_write_patable(&dev, pa, CC1101_PATABLE_MAX), 0);
    CHECK_INT(f.len[0], CC1101_PATABLE_MAX + 1);
    CHECK_INT(f.tx[0][0], 0x7E);

    /* TX FIFO burst (AC7: FIFO bytes). */
    setup_tx(&dev, &f);
    uint8_t fifo[2] = { 0xDE, 0xAD };
    CHECK_INT(cc1101_write_fifo(&dev, fifo, 2), 0);
    CHECK_INT(f.len[0], 3);
    CHECK_INT(f.tx[0][0], 0x7F);           /* BURST | TXFIFO */
    CHECK_INT(f.tx[0][1], 0xDE);
    CHECK_INT(f.tx[0][2], 0xAD);
    CHECK_INT(cc1101_write_fifo(&dev, fifo, CC1101_BURST_MAX + 1), -EINVAL);

    /* Raw transmit: SIDLE, SFTX, (data 0), STX, then level+delay per sample,
     * data 0, SIDLE. */
    setup_tx(&dev, &f);
    const int32_t dur[3] = { 100, -200, 50 };
    CHECK_INT(cc1101_transmit_raw(&dev, dur, 3), 0);
    CHECK_INT(f.n, 4);
    CHECK_INT(f.tx[0][0], CC1101_SIDLE);
    CHECK_INT(f.tx[1][0], CC1101_SFTX);
    CHECK_INT(f.tx[2][0], CC1101_STX);
    CHECK_INT(f.tx[3][0], CC1101_SIDLE);
    CHECK_INT(f.data_n, 5);
    CHECK_INT(f.data_lvl[0], 0);           /* pre-STX idle */
    CHECK_INT(f.data_lvl[1], 1);
    CHECK_INT(f.data_lvl[2], 0);
    CHECK_INT(f.data_lvl[3], 1);
    CHECK_INT(f.data_lvl[4], 0);           /* post-burst idle */
    CHECK_INT(f.dly_n, 3);
    CHECK_INT(f.dly[0], 100);
    CHECK_INT(f.dly[1], 200);
    CHECK_INT(f.dly[2], 50);

    /* Bad arguments and a transport with no data line. */
    setup_tx(&dev, &f);
    CHECK_INT(cc1101_transmit_raw(&dev, dur, 0), -EINVAL);
    CHECK_INT(cc1101_transmit_raw(&dev, NULL, 3), -EINVAL);
    setup(&dev, &f);                       /* no set_data on this transport */
    CHECK_INT(cc1101_transmit_raw(&dev, dur, 3), -ENOTSUP);
    CHECK_INT(f.n, 0);
}

/* The value written to `addr` by a two-byte single-register write, or -1. */
static int written_reg(const fake_t *f, uint8_t addr)
{
    for (int i = 0; i < f->n; i++)
        if (f->len[i] == 2 && f->tx[i][0] == addr) return f->tx[i][1];
    return -1;
}

static void test_rx_async(void)
{
    cc1101_t dev;
    fake_t f;
    setup(&dev, &f);
    CHECK_INT(cc1101_config_rx_async(&dev, CC1101_RX_OOK_650, 433920000u), 0);

    CHECK_INT(written_reg(&f, CC1101_IOCFG2), CC1101_IOCFG2_SERIAL_DATA);
    int pkt = written_reg(&f, CC1101_PKTCTRL0);
    CHECK(pkt >= 0);
    CHECK_INT((pkt >> 4) & 3, 3);
    int mdm2 = written_reg(&f, CC1101_MDMCFG2);
    CHECK_INT((mdm2 >> 4) & 7, 3);

    uint32_t w;
    CHECK_INT(cc1101_freq_word(CC1101_DEFAULT_XOSC_HZ, 433920000u, &w), 0);
    int found = 0;
    for (int i = 0; i < f.n; i++) {
        if (f.len[i] == 4 && f.tx[i][0] == (CC1101_BURST | CC1101_FREQ2)) {
            found = 1;
            CHECK_INT(f.tx[i][1], (w >> 16) & 0xFF);
            CHECK_INT(f.tx[i][2], (w >> 8) & 0xFF);
            CHECK_INT(f.tx[i][3], w & 0xFF);
        }
    }
    CHECK_INT(found, 1);
    CHECK_INT(f.len[f.n - 1], 1);
    CHECK_INT(f.tx[f.n - 1][0], CC1101_SRX);
}

static void test_rx_async_fsk_selects_2fsk(void)
{
    cc1101_t dev;
    fake_t f;
    setup(&dev, &f);
    CHECK_INT(cc1101_config_rx_async(&dev, CC1101_RX_2FSK_476, 868350000u), 0);
    CHECK_INT((written_reg(&f, CC1101_MDMCFG2) >> 4) & 7, 0);
    CHECK(written_reg(&f, CC1101_DEVIATN) >= 0);
}

static void test_rx_async_refusals_write_nothing(void)
{
    cc1101_t dev;
    fake_t f;
    setup(&dev, &f);
    CHECK_INT(cc1101_config_rx_async(&dev, CC1101_RX_PRESET_COUNT, 433920000u), -EINVAL);
    CHECK_INT(cc1101_config_rx_async(&dev, (cc1101_rx_preset_t)-1, 433920000u), -EINVAL);
    CHECK_INT(cc1101_config_rx_async(&dev, CC1101_RX_OOK_270, 100000000u), -EINVAL);
    CHECK_INT(f.n, 0);
}

static void test_force_gdo2(void)
{
    cc1101_t dev;
    fake_t f;
    setup(&dev, &f);
    CHECK_INT(cc1101_force_gdo2(&dev, 0), 0);
    CHECK_INT(cc1101_force_gdo2(&dev, 1), 0);
    CHECK_INT(f.n, 2);
    CHECK_INT(f.len[0], 2);
    CHECK_INT(f.tx[0][0], CC1101_IOCFG2);
    CHECK_INT(f.tx[0][1], 0x2F);
    CHECK_INT(f.tx[1][0], CC1101_IOCFG2);
    CHECK_INT(f.tx[1][1], 0x6F);
}

/*
 * SUBGHZ-04 AC5/AC6 — the full async preset register sets.
 *
 * Source of the expected values: TI CC1101 data sheet SWRS061 (register map,
 * section 29) and the asynchronous-serial preset configurations the Flipper
 * Zero publishes for its sub-GHz radio (OOK 270 / 650 kHz, 2-FSK 2.38 / 47.6 kHz
 * deviation), re-entered here by hand as hardware facts. A column per register,
 * in the order the library writes them.
 */
typedef struct {
    uint8_t regs[18][2];
    int     n;
    uint8_t patable[8];
} want_t;

static const want_t WANT_OOK_270 = {
    { {0x02,0x0D},{0x03,0x47},{0x08,0x32},{0x0B,0x06},{0x14,0x00},{0x13,0x00},{0x12,0x30},
      {0x11,0x32},{0x10,0x67},{0x18,0x18},{0x19,0x18},{0x1D,0x40},{0x1C,0x00},{0x1B,0x03},
      {0x20,0xFB},{0x22,0x11},{0x21,0xB6} }, 17,
    { 0x00, 0xC0, 0, 0, 0, 0, 0, 0 } };
static const want_t WANT_OOK_650 = {
    { {0x02,0x0D},{0x03,0x47},{0x08,0x32},{0x0B,0x06},{0x14,0x00},{0x13,0x00},{0x12,0x30},
      {0x11,0x32},{0x10,0x17},{0x18,0x18},{0x19,0x18},{0x1D,0x91},{0x1C,0x00},{0x1B,0x07},
      {0x20,0xFB},{0x22,0x11},{0x21,0xB6} }, 17,
    { 0x00, 0xC0, 0, 0, 0, 0, 0, 0 } };
static const want_t WANT_2FSK_238 = {
    { {0x02,0x0D},{0x03,0x47},{0x08,0x32},{0x0B,0x06},{0x14,0x00},{0x13,0x02},{0x12,0x04},
      {0x11,0x93},{0x10,0x67},{0x15,0x04},{0x18,0x18},{0x19,0x16},{0x1D,0x91},{0x1C,0x00},
      {0x1B,0x07},{0x20,0xFB},{0x22,0x10},{0x21,0x56} }, 18,
    { 0xC0, 0, 0, 0, 0, 0, 0, 0 } };
static const want_t WANT_2FSK_476 = {
    { {0x02,0x0D},{0x03,0x47},{0x08,0x32},{0x0B,0x06},{0x14,0x00},{0x13,0x02},{0x12,0x04},
      {0x11,0x93},{0x10,0x67},{0x15,0x47},{0x18,0x18},{0x19,0x16},{0x1D,0x91},{0x1C,0x00},
      {0x1B,0x07},{0x20,0xFB},{0x22,0x10},{0x21,0x56} }, 18,
    { 0xC0, 0, 0, 0, 0, 0, 0, 0 } };

static const want_t *want_for(cc1101_rx_preset_t p)
{
    switch (p) {
    case CC1101_RX_OOK_270:  return &WANT_OOK_270;
    case CC1101_RX_OOK_650:  return &WANT_OOK_650;
    case CC1101_RX_2FSK_238: return &WANT_2FSK_238;
    default:                 return &WANT_2FSK_476;
    }
}

/* Transfers [first, first + w->n) are the pairs, the next is PATABLE. */
static void check_table(const fake_t *f, int first, const want_t *w, const uint8_t *pa)
{
    for (int i = 0; i < w->n; i++) {
        CHECK_INT(f->len[first + i], 2);
        CHECK_INT(f->tx[first + i][0], w->regs[i][0]);
        CHECK_INT(f->tx[first + i][1], w->regs[i][1]);
    }
    CHECK_INT(f->len[first + w->n], 9);
    CHECK_INT(f->tx[first + w->n][0], 0x7E);
    for (int i = 0; i < 8; i++) CHECK_INT(f->tx[first + w->n][1 + i], pa[i]);
}

static void test_presets_load_the_full_register_sets_on_rx(void)
{
    for (int p = 0; p < CC1101_RX_PRESET_COUNT; p++) {
        cc1101_t dev;
        fake_t f;
        setup(&dev, &f);
        const want_t *w = want_for((cc1101_rx_preset_t)p);
        CHECK_INT(cc1101_config_rx_async(&dev, (cc1101_rx_preset_t)p, 433920000u), 0);
        CHECK_INT(f.tx[0][0], CC1101_SIDLE);
        check_table(&f, 1, w, w->patable);
        int after = 1 + w->n + 1;
        /* The T-Embed's pin map: demod data on GDO2, GDO0 released. */
        CHECK_INT(f.tx[after][0], 0x00);     CHECK_INT(f.tx[after][1], 0x0D);
        CHECK_INT(f.tx[after + 1][0], 0x02); CHECK_INT(f.tx[after + 1][1], 0x2E);
        CHECK_INT(f.len[after + 2], 4);
        CHECK_INT(f.tx[after + 2][0], 0x4D);
        CHECK_INT(f.n, after + 4);
        CHECK_INT(f.tx[f.n - 1][0], CC1101_SRX);
    }
}

static void test_presets_load_the_full_register_sets_on_tx(void)
{
    for (int p = 0; p < CC1101_RX_PRESET_COUNT; p++) {
        cc1101_t dev;
        fake_t f;
        setup_tx(&dev, &f);
        const want_t *w = want_for((cc1101_rx_preset_t)p);
        CHECK_INT(cc1101_config_tx_preset(&dev, (cc1101_rx_preset_t)p, 0), 0);
        CHECK_INT(f.tx[0][0], CC1101_SIDLE);
        check_table(&f, 1, w, w->patable);
        CHECK_INT(f.n, 1 + w->n + 1);
    }
}

static void test_tx_deviation_follows_the_preset_and_power_the_on_level(void)
{
    cc1101_t dev;
    fake_t f;
    setup_tx(&dev, &f);
    CHECK_INT(cc1101_config_tx_preset(&dev, CC1101_RX_2FSK_238, 0x12), 0);
    CHECK_INT(written_reg(&f, CC1101_DEVIATN), 0x04);
    CHECK_INT(f.tx[f.n - 1][1], 0x12);       /* PATABLE[0] of 2-FSK */
    CHECK_INT(f.tx[f.n - 1][2], 0x00);

    setup_tx(&dev, &f);
    CHECK_INT(cc1101_config_tx_preset(&dev, CC1101_RX_2FSK_476, 0), 0);
    CHECK_INT(written_reg(&f, CC1101_DEVIATN), 0x47);
    CHECK_INT(f.tx[f.n - 1][1], 0xC0);

    setup_tx(&dev, &f);
    CHECK_INT(cc1101_config_tx_preset(&dev, CC1101_RX_OOK_650, 0x12), 0);
    CHECK_INT(f.tx[f.n - 1][1], 0x00);       /* PATABLE[0] stays off */
    CHECK_INT(f.tx[f.n - 1][2], 0x12);

    setup_tx(&dev, &f);
    CHECK_INT(cc1101_config_tx_preset(&dev, CC1101_RX_PRESET_COUNT, 0), -EINVAL);
    CHECK_INT(f.n, 0);
}

static void test_a_custom_preset_writes_exactly_its_pairs_and_patable(void)
{
    static const cc1101_reg_t regs[] = { {0x02, 0x0D}, {0x10, 0xF7}, {0x15, 0x30}, {0x2E, 0x09} };
    static const uint8_t pa[8] = { 0x00, 0x12, 0x0E, 0x60, 0x50, 0x80, 0xC0, 0xC8 };
    cc1101_t dev;
    fake_t f;
    setup_tx(&dev, &f);
    CHECK_INT(cc1101_config_custom_tx(&dev, regs, 4, pa), 0);
    CHECK_INT(f.n, 1 + 4 + 1);
    CHECK_INT(f.tx[0][0], CC1101_SIDLE);
    for (int i = 0; i < 4; i++) {
        CHECK_INT(f.tx[1 + i][0], regs[i].addr);
        CHECK_INT(f.tx[1 + i][1], regs[i].val);
    }
    CHECK_INT(f.len[5], 9);
    for (int i = 0; i < 8; i++) CHECK_INT(f.tx[5][1 + i], pa[i]);

    /* A register past 0x2E refuses the whole set before a byte goes out. */
    static const cc1101_reg_t bad[] = { {0x02, 0x0D}, {0x2F, 0x01} };
    setup_tx(&dev, &f);
    CHECK_INT(cc1101_load_regs(&dev, bad, 2, pa), -EINVAL);
    CHECK_INT(f.n, 0);

    setup(&dev, &f);
    CHECK_INT(cc1101_config_custom_rx(&dev, regs, 4, pa, 433920000u), 0);
    CHECK_INT(f.tx[f.n - 1][0], CC1101_SRX);
    CHECK_INT(cc1101_config_custom_rx(&dev, regs, 4, pa, 100000000u), -EINVAL);
}

static void test_preset_table_is_exposed(void)
{
    const cc1101_reg_t *r;
    size_t n;
    const uint8_t *pa;
    CHECK_INT(cc1101_preset_regs(CC1101_RX_OOK_650, &r, &n, &pa), 0);
    CHECK_INT(n, 17);
    CHECK_INT(pa[1], 0xC0);
    CHECK_INT(cc1101_preset_regs(CC1101_RX_PRESET_COUNT, &r, &n, &pa), -EINVAL);
}

/* SUBGHZ-04 AC14: no region lock; the chip's bands are the only limit. A
 * frequency outside them is -EINVAL, edges included. */
static void test_chip_band_edges(void)
{
    static const struct { uint32_t hz; int want; } c[] = {
        { 299999999u, -EINVAL }, { 300000000u, 0 }, { 348000000u, 0 }, { 348000001u, -EINVAL },
        { 386999999u, -EINVAL }, { 387000000u, 0 }, { 464000000u, 0 }, { 464000001u, -EINVAL },
        { 778999999u, -EINVAL }, { 779000000u, 0 }, { 928000000u, 0 }, { 928000001u, -EINVAL },
        { 0u, -EINVAL },
    };
    uint32_t w;
    for (size_t i = 0; i < sizeof(c) / sizeof(c[0]); i++)
        CHECK_INT(cc1101_freq_word(26000000u, c[i].hz, &w), c[i].want);
    cc1101_t dev;
    fake_t f;
    setup(&dev, &f);
    CHECK_INT(cc1101_set_freq(&dev, 500000000u), -EINVAL);
    CHECK_INT(f.n, 0);
    CHECK_INT(cc1101_set_freq(&dev, 915000000u), 0);
}

int main(void)
{
    test_framing();
    test_freq();
    test_rssi();
    test_chip_rdyn();
    test_rssi_sync();
    test_ids();
    test_tx();
    test_rx_async();
    test_rx_async_fsk_selects_2fsk();
    test_rx_async_refusals_write_nothing();
    test_force_gdo2();
    test_presets_load_the_full_register_sets_on_rx();
    test_presets_load_the_full_register_sets_on_tx();
    test_tx_deviation_follows_the_preset_and_power_the_on_level();
    test_a_custom_preset_writes_exactly_its_pairs_and_patable();
    test_preset_table_is_exposed();
    test_chip_band_edges();
    return t_report("test_cc1101");
}
