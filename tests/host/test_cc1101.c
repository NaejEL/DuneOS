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
}

static void setup(cc1101_t *dev, fake_t *f)
{
    memset(f, 0, sizeof(*f));
    cc1101_transport_t tp = { fake_xfer, fake_delay, f };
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

    /* Receive only: the transmit strobe never reaches the bus. */
    setup(&dev, &f);
    CHECK_INT(cc1101_strobe(&dev, 0x35), -EINVAL);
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

int main(void)
{
    test_framing();
    test_freq();
    test_rssi();
    test_chip_rdyn();
    test_rssi_sync();
    test_ids();
    return t_report("test_cc1101");
}
